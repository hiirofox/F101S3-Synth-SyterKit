#pragma once

#include <lib/fatfs/ff.h>

FRESULT synth_f_mount(FATFS *fs, const TCHAR *path, BYTE opt);
FRESULT synth_f_open(FIL *file, const TCHAR *path, BYTE mode);
FRESULT synth_f_close(FIL *file);
FRESULT synth_f_read(FIL *file, void *buffer, UINT bytes, UINT *read);
FRESULT synth_f_lseek(FIL *file, FSIZE_t offset);
FRESULT synth_f_opendir(DIR *dir, const TCHAR *path);
FRESULT synth_f_readdir(DIR *dir, FILINFO *info);
FRESULT synth_f_closedir(DIR *dir);
