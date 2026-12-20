#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int backing_file(int pid, struct stat *info)
{
    char path[128], target[PATH_MAX];
    snprintf(path, sizeof(path), "/proc/%d/fd", pid);
    DIR *files = opendir(path);
    if (!files)
        return -1;
    int file = -1;
    struct dirent *entry;
    while ((entry = readdir(files))) {
        ssize_t count = readlinkat(dirfd(files), entry->d_name, target, sizeof(target) - 1);
        if (count <= 0)
            continue;
        target[count] = 0;
        if (strcmp(target, "/memfd:uml-ram (deleted)") &&
            (!strstr(target, "/cache/um/") || !strstr(target, " (deleted)")))
            continue;
        file = openat(dirfd(files), entry->d_name, O_RDONLY | O_CLOEXEC);
        if (file < 0)
            continue;
        if (!fstat(file, info) && S_ISREG(info->st_mode) && !info->st_nlink &&
            info->st_uid == getuid() && info->st_size >= 256L << 20)
            break;
        close(file);
        file = -1;
    }
    closedir(files);
    return file;
}

static long sample_process(int pid, int kernel, int *peak, int *leader)
{
    char path[128], line[512];
    snprintf(path, sizeof(path), "/proc/%d/status", pid);
    FILE *status = fopen(path, "r");
    if (!status)
        return -1;
    int parent = -1;
    char name[32] = "";
    while (fgets(line, sizeof(line), status)) {
        if (sscanf(line, "Name: %31s", name) && pid != kernel && strcmp(name, "uml-userspace"))
            break;
        if (sscanf(line, "PPid: %d", &parent) == 1)
            break;
    }
    fclose(status);
    if (pid != kernel && (parent != kernel || strcmp(name, "uml-userspace")))
        return -1;
    snprintf(path, sizeof(path), "/proc/%d/smaps_rollup", pid);
    FILE *rollup = fopen(path, "r");
    if (!rollup)
        return -1;
    long pss = -1;
    while (fgets(line, sizeof(line), rollup))
        if (sscanf(line, "Pss: %ld", &pss) == 1)
            break;
    fclose(rollup);
    if (pid == kernel || pss < 0)
        return pss;
    snprintf(path, sizeof(path), "/proc/%d/maps", pid);
    FILE *maps = fopen(path, "r");
    if (!maps)
        return -1;
    int lines = 0;
    while (fgets(line, sizeof(line), maps))
        lines += strchr(line, '\n') != NULL;
    fclose(maps);
    if (lines > *peak) {
        *peak = lines;
        *leader = pid;
    }
    return pss;
}

int main(int argc, char **argv)
{
    if (argc != 2 || atoi(argv[1]) < 2)
        return 2;
    int pid = atoi(argv[1]);
    struct stat info;
    int file = backing_file(pid, &info);
    if (file < 0) {
        fprintf(stderr, "No readable UML backing file for this app uid\n");
        return 3;
    }
    size_t page = getpagesize(), length = info.st_size, pages = length / page;
    unsigned char *state = malloc(pages);
    void *area = mmap(NULL, length, PROT_NONE, MAP_SHARED, file, 0);
    if (!state || length % page || area == MAP_FAILED || mincore(area, length, state)) {
        perror("backing residency");
        return 4;
    }
    size_t resident = 0;
    for (size_t index = 0; index < pages; ++index)
        resident += state[index] & 1;
    free(state);
    munmap(area, length);
    close(file);
    DIR *proc = opendir("/proc");
    if (!proc)
        return 5;
    struct dirent *entry;
    int peak = 0, leader = 0, groups = 0;
    long total = 0;
    while ((entry = readdir(proc))) {
        int current = atoi(entry->d_name);
        if (current <= 1)
            continue;
        long pss = sample_process(current, pid, &peak, &leader);
        if (pss >= 0) {
            groups++;
            total += pss;
        }
    }
    closedir(proc);
    if (groups < 2 || !peak)
        return 6;
    printf("time=%ld kernel=%d groups=%d capacity_kib=%zu backing_kib=%zu blocks_kib=%lld pss_kib=%ld max_maps=%d owner=%d\n",
           (long)time(NULL), pid, groups, length / 1024, resident * page / 1024,
           (long long)info.st_blocks / 2, total, peak, leader);
    return 0;
}
