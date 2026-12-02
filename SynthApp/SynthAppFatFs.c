#include "SynthAppFatFs.h"

/* Compile the existing FatFs source as a private, read-only app instance.
 * Keep the SDK's minimal instance and disk backend unchanged. */
_Static_assert(FF_FS_READONLY && FF_USE_FASTSEEK, "read-only FatFs with Fast Seek required");
#undef FF_FS_MINIMIZE
#define FF_FS_MINIMIZE 1

#define f_mount    synth_f_mount
#define f_open     synth_f_open
#define f_close    synth_f_close
#define f_read     synth_f_read
#define f_lseek    synth_f_lseek
#define f_opendir  synth_f_opendir
#define f_readdir  synth_f_readdir
#define f_closedir synth_f_closedir
#include "../lib/fatfs/ff.c"
