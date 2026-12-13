#ifndef INC_MENU_H_
#define INC_MENU_H_

#include "main.h"
#include <stdint.h>

#define MENU_LCD_INDEX              0

#define ENCODER_BUTTON_ACTIVE       GPIO_PIN_RESET

#define BEEPER_ACTIVE_STATE         GPIO_PIN_SET
#define BEEPER_INACTIVE_STATE       GPIO_PIN_RESET

#define BUTTON_DEBOUNCE_TIME        30U
#define BEEPER_CLICK_TIME           80U

#define THREAD_DIR_RIGHT            0U
#define THREAD_DIR_LEFT             1U

typedef enum
{
    MENU_IDX_THREAD_PITCH = 0,
    MENU_IDX_MOTOR_SPEED,
    MENU_IDX_ENCODER_PULSE,
    MENU_IDX_ENCODER_RATIO,
    MENU_IDX_MICROSTEPPING,
    MENU_IDX_MOTOR_PULSE,
    MENU_IDX_GAM_PITCH,
    MENU_IDX_THREAD_DIRECTION,
    MENU_IDX_ANGLE_MODE,
    MENU_IDX_EXIT,
    MENU_ITEM_COUNT
} MenuItemIndex_t;

void Menu_Init(void);
void Menu_Process(void);

int32_t Menu_GetValue(uint8_t index);
float Menu_GetValueFloat(uint8_t index);

uint8_t Menu_GetThreadDirection(void);

uint8_t Menu_SetValueFromStorage(uint8_t index, int32_t value);
void Menu_LoadDefaults(void);

/* ????? ?????????? ???? ???? */
void Menu_SetCurrentRPM(float rpm);
float Menu_GetCurrentRPM(void);

void Menu_SetCurrentAngle(float angle);
float Menu_GetCurrentAngle(void);

#endif /* INC_MENU_H_ */
