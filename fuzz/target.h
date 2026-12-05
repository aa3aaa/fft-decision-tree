/* target.h: what load.c shares with replay.c. */
#ifndef FCP_FUZZ_TARGET_H
#define FCP_FUZZ_TARGET_H

#include <stddef.h>
#include <stdint.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

extern uint64_t fcp_plans_run; /* plans that were loaded and run so far */
extern const char
    *fcp_replay_path; /* the file being replayed, for the messages; NULL in a fuzzer */

#endif
