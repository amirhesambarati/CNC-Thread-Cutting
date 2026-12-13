#include "main.h"
#include "LCD.h"
#include "fatfs.h"
#include "uSD.h"
#include "menu.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

extern char USERPath[4];
extern FATFS USERFatFS;
extern FIL USERFile;

#define SETTINGS_FILE       "Settings.TXT"
#define SETTINGS_BUFFER_SIZE 256U

static const char * const SettingKeys[MENU_ITEM_COUNT] =
{
    "thread_pitch=",
    "motor_speed=",
    "encoder_pulse=",
    "encoder_ratio=",
    "microstepping=",
    "motor_pulse=",
    "lead_screw_pitch=",
    "thread_direction="
};

FRESULT Fatfs_write(void)
{
    FRESULT result;
    UINT bytes_written = 0U;
    char buffer[SETTINGS_BUFFER_SIZE];
    size_t used = 0U;
    uint8_t i;

    for (i = 0U; i < MENU_ITEM_COUNT; i++)
    {
        int written;

        written = snprintf(&buffer[used],
                           sizeof(buffer) - used,
                           "%s%ld\r\n",
                           SettingKeys[i],
                           (long)Menu_GetValue(i));

        if (written < 0 || (size_t)written >= (sizeof(buffer) - used))
        {
            LCD_Puts(0, 3, "Settings too large");
            return FR_INVALID_PARAMETER;
        }

        used += (size_t)written;
    }

    result = f_open(&USERFile,
                    SETTINGS_FILE,
                    FA_CREATE_ALWAYS | FA_WRITE);

    if (result != FR_OK)
    {
        LCD_Puts(0, 3, "File open Error");
        return result;
    }

    result = f_write(&USERFile,
                     buffer,
                     (UINT)used,
                     &bytes_written);

    if (result == FR_OK && bytes_written != (UINT)used)
    {
        result = FR_DISK_ERR;
    }

    if (result == FR_OK)
    {
        result = f_sync(&USERFile);
    }

    {
        FRESULT close_result = f_close(&USERFile);

        if (result == FR_OK)
        {
            result = close_result;
        }
    }

    if (result == FR_OK)
    {
        LCD_Puts(0, 3, "Settings saved");
    }
    else
    {
        LCD_Puts(0, 3, "File write Error");
    }

    return result;
}


static uint8_t ParseSetting(const char *text,
                            const char *key,
                            int32_t *value)
{
    const char *position;
    char *end_pointer;
    long parsed;

    position = strstr(text, key);
    if (position == NULL)
    {
        return 0U;
    }

    position += strlen(key);
    parsed = strtol(position, &end_pointer, 10);

    if (end_pointer == position)
    {
        return 0U;
    }

    if (parsed > INT32_MAX || parsed < INT32_MIN)
    {
        return 0U;
    }

    *value = (int32_t)parsed;
    return 1U;
}

FRESULT Fatfs_read(void)
{
    FRESULT result;
    UINT bytes_read = 0U;
    char buffer[SETTINGS_BUFFER_SIZE];
    int32_t values[MENU_ITEM_COUNT];
    uint8_t i;

    result = f_open(&USERFile, SETTINGS_FILE, FA_READ);
    if (result != FR_OK)
    {
        LCD_Puts(0, 3, "Settings not found");
        return result;
    }

    result = f_read(&USERFile,
                    buffer,
                    sizeof(buffer) - 1U,
                    &bytes_read);

    {
        FRESULT close_result = f_close(&USERFile);

        if (result == FR_OK)
        {
            result = close_result;
        }
    }

    if (result != FR_OK)
    {
        LCD_Puts(0, 3, "File read Error");
        return result;
    }

    if (bytes_read == 0U)
    {
        LCD_Puts(0, 3, "Settings file empty");
        return FR_INVALID_PARAMETER;
    }

    buffer[bytes_read] = '\0';

    /*
     * ??? ????? ?????? ?? ??????? ????????? ? ?????????? ????????
     * ?? ??? ???? ???? ????? ??? ???? ?? ??? ????? ???????.
     */
    for (i = 0U; i < MENU_ITEM_COUNT; i++)
    {
        if (ParseSetting(buffer, SettingKeys[i], &values[i]) == 0U)
        {
            LCD_Puts(0, 3, "Invalid settings");
            return FR_INVALID_PARAMETER;
        }
    }

    /*
     * ??????? ?? ???? API ??? ????? ??????? ?? ??????? min/max ????? ???.
     */
    for (i = 0U; i < MENU_ITEM_COUNT; i++)
    {
        if (Menu_SetValueFromStorage(i, values[i]) == 0U)
        {
            LCD_Puts(0, 3, "Value out of range");
            return FR_INVALID_PARAMETER;
        }
    }

    LCD_Puts(0, 3, "Settings loaded     ");
    return FR_OK;
}

void uSd_init(void)
{
    FRESULT result;

    if (HAL_GPIO_ReadPin(uSD_SW_GPIO_Port, uSD_SW_Pin) == GPIO_PIN_SET)
    {
        LCD_Puts(0, 3, "uSD not found       ");
        return;
    }

    /*
     * ???? ?????? ???? ??? ?? mount? ??????? ??? 1 ???.
     * ??? USERPath ?? ????? ???? ????? ????? ???? ???? ?? ??? ?????.
     */
    result = f_mount(&USERFatFS, (TCHAR const *)USERPath, 1);

    if (result != FR_OK)
    {
        LCD_Puts(0, 3, "FatFs mount Error");
        return;
    }

    result = Fatfs_read();

    /*
     * ??? ???? ???? ???? ?????? ???? ??????? ?? ???????? ???? ??? ????.
     */
    if (result != FR_OK)
    {
        (void)Fatfs_write();
    }
}

FRESULT uSd_save_file(void)
{
    return Fatfs_write();
}

