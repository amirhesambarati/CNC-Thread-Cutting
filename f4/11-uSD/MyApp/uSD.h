#ifndef USD_H
#define USD_H

#include "ff.h"

FRESULT Fatfs_read(void);
FRESULT Fatfs_write(void);

void uSd_init(void);
FRESULT uSd_save_file(void);

#endif
