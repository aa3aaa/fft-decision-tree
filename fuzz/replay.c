/* replay.c: runs a fuzz target on files, without libFuzzer, so in any build: MSan and
 * -fbounds-safety have no libFuzzer here, and the release core has no sanitizer.
 *
 * Usage: fuzz_replay MIN_PLANS (FILE | DIR)...
 * Of a directory it takes every file with no extension or with .blob. It fails if an input makes
 * the target fail, if a file cannot be read, or if fewer than MIN_PLANS plans ran.
 */
#define _DEFAULT_SOURCE /* glibc's dirent.h, with -std=c17 */
#include <dirent.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "target.h"

static unsigned long files;

static void replay(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL || fseek(f, 0, SEEK_END) != 0) {
        perror(path);
        exit(1);
    }
    const long size = ftell(f);
    uint8_t *data = malloc(size > 0 ? (size_t)size : 1);
    rewind(f);
    if (size < 0 || data == NULL || fread(data, 1, (size_t)size, f) != (size_t)size) {
        perror(path);
        exit(1);
    }
    fclose(f);
    fcp_replay_path = path;
    LLVMFuzzerTestOneInput(data, (size_t)size);
    free(data);
    ++files;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s MIN_PLANS (FILE | DIR)...\n", argv[0]);
        return 2;
    }
    for (int i = 2; i < argc; ++i) {
        DIR *d = opendir(argv[i]);
        if (d == NULL) {
            replay(argv[i]);
            continue;
        }
        for (const struct dirent *e; (e = readdir(d)) != NULL;) {
            const char *dot = strrchr(e->d_name, '.');
            if (dot != NULL && strcmp(dot, ".blob") != 0)
                continue;
            char path[4096];
            snprintf(path, sizeof path, "%s/%s", argv[i], e->d_name);
            replay(path);
        }
        closedir(d);
    }
    const unsigned long least = strtoul(argv[1], NULL, 10);
    printf("%lu files, %llu plans run\n", files, (unsigned long long)fcp_plans_run);
    return fcp_plans_run >= least && files != 0 ? 0 : 1;
}
