// SPDX-License-Identifier: GPL-2.0-only
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define DEVICE_NAME "bh1750-course"
#define SYSFS_PATTERN "/sys/bus/iio/devices/iio:device*"
#define MAX_RAW 65535UL

static volatile sig_atomic_t stop;

static void stop_sampling(int sig)
{
    (void)sig;
    stop = 1;
}

static int read_attribute(int device, const char *name, char *value, size_t size)
{
    int fd = openat(device, name, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;

    ssize_t length = read(fd, value, size - 1);
    int read_error = errno;
    close(fd);
    if (length <= 0 || (size_t)length == size - 1) {
        errno = length < 0 ? read_error : EIO;
        return -1;
    }
    while (length > 0 && isspace((unsigned char)value[length - 1]))
        --length;
    value[length] = '\0';
    return 0;
}

static int open_device(const char *path)
{
    int device = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (device < 0)
        return -1;

    char name[64];
    if (read_attribute(device, "name", name, sizeof(name)) == 0 &&
        strcmp(name, DEVICE_NAME) == 0)
        return device;

    close(device);
    errno = ENODEV;
    return -1;
}

static int find_device(void)
{
    glob_t paths;
    int status = glob(SYSFS_PATTERN, 0, NULL, &paths);
    int device = -1;
    int error = ENODEV;

    if (status == 0) {
        for (size_t i = 0; i < paths.gl_pathc; ++i) {
            int candidate = open_device(paths.gl_pathv[i]);
            if (candidate < 0)
                continue;
            if (device >= 0) {
                close(candidate);
                close(device);
                device = -1;
                error = EEXIST;
                fprintf(stderr, "Multiple %s devices. Select one with -d.\n", DEVICE_NAME);
                break;
            }
            device = candidate;
        }
    } else if (status != GLOB_NOMATCH) {
        error = status == GLOB_NOSPACE ? ENOMEM : EIO;
    }
    globfree(&paths);
    errno = error;
    return device;
}

static int parse_uint(const char *text, unsigned long min, unsigned long max,
                      unsigned long *result)
{
    if (*text < '0' || *text > '9')
        return -1;

    char *end;
    errno = 0;
    unsigned long value = strtoul(text, &end, 10);
    if (errno || *end || value < min || value > max)
        return -1;
    *result = value;
    return 0;
}

static int sample(int device, unsigned long *raw, double *scale)
{
    char value[64];
    if (read_attribute(device, "in_illuminance_raw", value, sizeof(value)) < 0)
        return -1;
    if (parse_uint(value, 0, MAX_RAW, raw) < 0) {
        errno = EPROTO;
        return -1;
    }
    if (read_attribute(device, "in_illuminance_scale", value, sizeof(value)) < 0)
        return -1;

    char *end;
    errno = 0;
    *scale = strtod(value, &end);
    if (errno || end == value || *end || !isfinite(*scale) || *scale <= 0 ||
        !isfinite(MAX_RAW * *scale)) {
        errno = EPROTO;
        return -1;
    }
    return 0;
}

static int wait_interval(struct timespec wake, unsigned long interval_ms)
{
    wake.tv_sec += (time_t)(interval_ms / 1000);
    wake.tv_nsec += (long)(interval_ms % 1000) * 1000000L;
    if (wake.tv_nsec >= 1000000000L) {
        ++wake.tv_sec;
        wake.tv_nsec -= 1000000000L;
    }

    int result;
    do {
        result = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &wake, NULL);
    } while (result == EINTR && !stop);
    if (result && !(result == EINTR && stop)) {
        errno = result;
        return -1;
    }
    return 0;
}

static void usage(FILE *out, const char *program)
{
    fprintf(out, "Usage: %s [-d IIO_DIR] [-i MILLISECONDS] [-n COUNT] [-o NEW_CSV]\n"
                 "Defaults: auto-select %s, 1000 ms, sample until interrupted.\n",
            program, DEVICE_NAME);
}

int main(int argc, char **argv)
{
    const char *device_path = NULL;
    const char *csv_path = NULL;
    unsigned long interval_ms = 1000;
    unsigned long count = 0;
    int option;

    while ((option = getopt(argc, argv, "hd:i:n:o:")) != -1) {
        switch (option) {
        case 'h': usage(stdout, argv[0]); return 0;
        case 'd': device_path = optarg; break;
        case 'i':
            if (parse_uint(optarg, 1, 86400000, &interval_ms) < 0)
                goto invalid;
            break;
        case 'n':
            if (parse_uint(optarg, 1, 1000000000, &count) < 0)
                goto invalid;
            break;
        case 'o': csv_path = optarg; break;
        default: goto invalid;
        }
    }
    if (optind != argc)
        goto invalid;

    int device = device_path ? open_device(device_path) : find_device();
    if (device < 0) {
        perror(device_path ? device_path : DEVICE_NAME);
        return 1;
    }

    struct sigaction action = { .sa_handler = stop_sampling };
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);

    FILE *csv = NULL;
    int status = 1;
    if (csv_path) {
        csv = fopen(csv_path, "wx");
        if (!csv || fprintf(csv, "timestamp,raw,scale,lux\n") < 0 || fflush(csv) == EOF) {
            perror(csv_path);
            goto out;
        }
    }

    for (;;) {
        struct timespec started;
        unsigned long raw;
        double scale;
        char timestamp[40];
        struct tm local;

        if (stop)
            break;
        if (clock_gettime(CLOCK_MONOTONIC, &started) < 0 || sample(device, &raw, &scale) < 0) {
            if (stop && errno == EINTR)
                break;
            perror("Reading BH1750 IIO sample");
            goto out;
        }
        time_t now = time(NULL);
        if (now == (time_t)-1 || !localtime_r(&now, &local) ||
            !strftime(timestamp, sizeof(timestamp), "%Y-%m-%dT%H:%M:%S%z", &local)) {
            fputs("Cannot format the sample timestamp.\n", stderr);
            goto out;
        }
        double lux = raw * scale;
        if (printf("%s raw=%lu scale=%.9f lux=%.3f\n", timestamp, raw, scale, lux) < 0 ||
            fflush(stdout) == EOF) {
            perror("stdout");
            goto out;
        }
        if (csv && (fprintf(csv, "%s,%lu,%.9f,%.3f\n", timestamp, raw, scale, lux) < 0 ||
                    fflush(csv) == EOF)) {
            perror(csv_path);
            goto out;
        }
        if (stop || (count && --count == 0))
            break;
        if (wait_interval(started, interval_ms) < 0) {
            perror("Waiting for sample interval");
            goto out;
        }
    }
    status = 0;

out:
    if (csv && fclose(csv) == EOF) {
        perror(csv_path);
        status = 1;
    }
    close(device);
    return status;
invalid:
    usage(stderr, argv[0]);
    return 2;
}
