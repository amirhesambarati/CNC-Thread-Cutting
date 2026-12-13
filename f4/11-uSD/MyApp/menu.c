#include "menu.h"
#include "LCD.h"
#include "usart-get-position.h"

#include <stdio.h>
#include <string.h>
#include "uSD.h"

/* =========================================================
 * LCD / UI configuration & Throttling
 * ========================================================= */
#define LCD_COLS                        20U
#define LCD_ROWS                        4U

#define ENCODER_DEBOUNCE_TIME           2U

/* ??? ???? ???????: 100 ?????????? */
#define LCD_REFRESH_INTERVAL_MS         100U

/* ???? ????? ???????????? ???? ?????? RPM ? ?????: 200 ?????????? */
#define UI_DATA_REFRESH_INTERVAL_MS     200U

/* ????? ?????? ??? ???? ????? (1.5 ?????) */
#define SD_SAVE_DELAY_MS                1500U

#define DEFAULT_ENCODER_PPR             200U

static uint8_t SettingsChanged = 0U;
static uint8_t SavePending = 0U;
static uint32_t SaveTriggerTime = 0U;
static uint32_t LastLcdUpdateTime = 0U;

/* =========================================================
 * Data model
 * ========================================================= */

typedef enum
{
    ITEM_TYPE_NUMERIC = 0,
    ITEM_TYPE_LIST,
    ITEM_TYPE_ACTION_VIEW,
    ITEM_TYPE_ACTION_EXIT
} MenuItemType_t;

typedef enum
{
    UI_MODE_HOME = 0,
    UI_MODE_MENU,
    UI_MODE_EDIT_NUMERIC,
    UI_MODE_EDIT_LIST,
    UI_MODE_VIEW_ANGLE
} UI_Mode_t;

typedef struct
{
    const char *name;
    MenuItemType_t type;

    /* internal stored value */
    int32_t value;
    int32_t minValue;
    int32_t maxValue;

    /* internal scale for logic/API */
    uint16_t internalScale;

    /* display formatting */
    uint16_t displayScale;
    uint8_t displayDecimals;

    /* edit step setup */
    uint8_t stepCount;
    int32_t steps[7];
} MenuItem_t;

/* =========================================================
 * Constants
 * ========================================================= */
static const char *ThreadDirNames[] =
{
    "Right-hand",
    "Left-hand"
};

#define THREAD_DIR_COUNT   ((uint8_t)(sizeof(ThreadDirNames) / sizeof(ThreadDirNames[0])))

/* =========================================================
 * Menu items
 * ========================================================= */
static MenuItem_t MenuItems[MENU_ITEM_COUNT] =
{
    {
        "Thread Pitch",
        ITEM_TYPE_NUMERIC,
        500,        /* 0.500 internal, shown as 0.50 */
        10,         /* 0.010 */
        10000,      /* 10.000 */
        1000,
        1000,
        2,
        3,
        {1000, 100, 10, 0, 0, 0, 0}
    },
    {
        "Motor Speed",
        ITEM_TYPE_NUMERIC,
        20000000,  /* 20000.000 */
        0,
        30000000,  /* 30000.000 */
        1000,
        1000,
        3,
        7,
        {10000000, 1000000, 100000, 10000, 1000, 100, 1}
    },
    {
        "Encoder Pulse",
        ITEM_TYPE_NUMERIC,
        200000,    /* 200.000 */
        0,
        9999000,
        1000,
        1000,
        3,
        7,
        {1000000, 100000, 10000, 1000, 100, 10, 1}
    },
    {
        "Encoder Ratio",
        ITEM_TYPE_NUMERIC,
        3375,      /* 3.375 */
        0,
        9999000,
        1000,
        1000,
        3,
        7,
        {1000000, 100000, 10000, 1000, 100, 10, 1}
    },
    {
        "Microstepping",
        ITEM_TYPE_NUMERIC,
        32000,
        0,
        9999000,
        1000,
        1000,
        3,
        7,
        {1000000, 100000, 10000, 1000, 100, 10, 1}
    },
    {
        "Motor Pulse",
        ITEM_TYPE_NUMERIC,
        200000,
        0,
        9999000,
        1000,
        1000,
        3,
        7,
        {1000000, 100000, 10000, 1000, 100, 10, 1}
    },
    {
        "Lead Screw Pitch",
        ITEM_TYPE_NUMERIC,
        4800,
        0,
        9999000,
        1000,
        1000,
        3,
        7,
        {1000000, 100000, 10000, 1000, 100, 10, 1}
    },
    {
        "Thread Direction",
        ITEM_TYPE_LIST,
        THREAD_DIR_RIGHT,
        THREAD_DIR_RIGHT,
        THREAD_DIR_LEFT,
        1,
        1,
        0,
        0,
        {0, 0, 0, 0, 0, 0, 0}
    },
    {
        "Angle Mode",
        ITEM_TYPE_ACTION_VIEW,
        0,
        0,
        0,
        1,
        1,
        0,
        0,
        {0, 0, 0, 0, 0, 0, 0}
    },
    {
        "< Exit to Main >",
        ITEM_TYPE_ACTION_EXIT,
        0,
        0,
        0,
        1,
        1,
        0,
        0,
        {0, 0, 0, 0, 0, 0, 0}
    }
};

/* =========================================================
 * UI state
 * ========================================================= */
static UI_Mode_t UiMode = UI_MODE_HOME;
static uint8_t DisplayNeedsUpdate = 1U;

static uint8_t MenuSelected = 0U;
static uint8_t MenuTopItem = 0U;

static uint8_t EditItemIndex = 0U;
static uint8_t EditStepIndex = 0U;

static float CurrentAngle = 0.0f;
static float LastDisplayedAngle = -9999.0f;

static float CurrentRPM = 0.0f;
static float LastDisplayedRPM = -9999.0f;
static int32_t LastDisplayedPitch = -999999;

static uint32_t LastPositionCalcTime = 0U;

/* =========================================================
 * Encoder state
 * ========================================================= */
static GPIO_PinState EncoderPulseLastRawState = GPIO_PIN_RESET;
static GPIO_PinState EncoderPulseStableState = GPIO_PIN_RESET;
static uint32_t EncoderPulseLastChangeTime = 0U;

/* =========================================================
 * Button state
 * ========================================================= */
static GPIO_PinState ButtonLastRawState = GPIO_PIN_SET;
static GPIO_PinState ButtonStableState = GPIO_PIN_SET;
static uint32_t ButtonLastChangeTime = 0U;

/* =========================================================
 * Beeper state
 * ========================================================= */
static uint8_t BeeperActive = 0U;
static uint32_t BeeperOffTime = 0U;

/* =========================================================
 * Helpers
 * ========================================================= */
static void Request_Save(void)
{
    SettingsChanged = 1U;
    SavePending = 1U;
    SaveTriggerTime = HAL_GetTick() + SD_SAVE_DELAY_MS;
}

static inline void Save_Process(void)
{
    if (SavePending != 0U)
    {
        if ((int32_t)(HAL_GetTick() - SaveTriggerTime) >= 0)
        {
            SavePending = 0U;
            (void)uSd_save_file();
        }
    }
}

static void Flush_SaveNow(void)
{
    if (SavePending != 0U)
    {
        SavePending = 0U;
        (void)uSd_save_file();
    }
}

static void LCD_WriteLine(uint8_t row, const char *text)
{
    char line[LCD_COLS + 1];
    uint8_t len;

    if (row >= LCD_ROWS)
    {
        return;
    }

    memset(line, ' ', LCD_COLS);
    line[LCD_COLS] = '\0';

    len = (uint8_t)strlen(text);
    if (len > LCD_COLS)
    {
        len = LCD_COLS;
    }

    memcpy(line, text, len);
    LCD_Puts(0, row, line);
}

static void Beeper_Start(uint32_t duration)
{
    HAL_GPIO_WritePin(BEEPER_GPIO_Port, BEEPER_Pin, BEEPER_ACTIVE_STATE);
    BeeperActive = 1U;
    BeeperOffTime = HAL_GetTick() + duration;
}

static inline void Beeper_Process(void)
{
    if (BeeperActive != 0U)
    {
        if ((int32_t)(HAL_GetTick() - BeeperOffTime) >= 0)
        {
            HAL_GPIO_WritePin(BEEPER_GPIO_Port, BEEPER_Pin, BEEPER_INACTIVE_STATE);
            BeeperActive = 0U;
        }
    }
}

static int8_t Encoder_Read(void)
{
    GPIO_PinState rawState = HAL_GPIO_ReadPin(BTN_EN1_GPIO_Port, BTN_EN1_Pin);
    uint32_t now = HAL_GetTick();

    if (rawState != EncoderPulseLastRawState)
    {
        EncoderPulseLastRawState = rawState;
        EncoderPulseLastChangeTime = now;
    }

    if ((now - EncoderPulseLastChangeTime) >= ENCODER_DEBOUNCE_TIME)
    {
        if (EncoderPulseStableState != rawState)
        {
            EncoderPulseStableState = rawState;

            if (EncoderPulseStableState == GPIO_PIN_SET)
            {
                if (HAL_GPIO_ReadPin(BTN_EN2_GPIO_Port, BTN_EN2_Pin) == GPIO_PIN_SET)
                {
                    return 1;
                }
                else
                {
                    return -1;
                }
            }
        }
    }

    return 0;
}

static uint8_t EncoderButton_Clicked(void)
{
    GPIO_PinState rawState = HAL_GPIO_ReadPin(BTN_ENC_GPIO_Port, BTN_ENC_Pin);
    uint32_t now = HAL_GetTick();

    if (rawState != ButtonLastRawState)
    {
        ButtonLastRawState = rawState;
        ButtonLastChangeTime = now;
    }

    if ((now - ButtonLastChangeTime) >= BUTTON_DEBOUNCE_TIME)
    {
        if (ButtonStableState != rawState)
        {
            ButtonStableState = rawState;

            if (ButtonStableState == ENCODER_BUTTON_ACTIVE)
            {
                return 1U;
            }
        }
    }

    return 0U;
}

static void EncoderButton_Synchronize(void)
{
    ButtonLastRawState = HAL_GPIO_ReadPin(BTN_ENC_GPIO_Port, BTN_ENC_Pin);
    ButtonStableState = ButtonLastRawState;
    ButtonLastChangeTime = HAL_GetTick();
}

static void Value_ToStringScaled(int32_t value,
                                 uint16_t scale,
                                 uint8_t decimals,
                                 char *buffer,
                                 uint32_t bufferSize)
{
    int32_t intPart;
    int32_t fracPart;

    if ((buffer == NULL) || (bufferSize == 0U))
    {
        return;
    }

    if (decimals == 0U)
    {
        snprintf(buffer, bufferSize, "%ld", (long)value);
        return;
    }

    intPart = value / (int32_t)scale;
    fracPart = value % (int32_t)scale;

    if (fracPart < 0)
    {
        fracPart = -fracPart;
    }

    if (decimals == 1U)
    {
        snprintf(buffer, bufferSize, "%ld.%01ld", (long)intPart, (long)(fracPart / (scale / 10)));
    }
    else if (decimals == 2U)
    {
        snprintf(buffer, bufferSize, "%ld.%02ld", (long)intPart, (long)(fracPart / (scale / 100)));
    }
    else if (decimals == 3U)
    {
        snprintf(buffer, bufferSize, "%ld.%03ld", (long)intPart, (long)fracPart);
    }
    else
    {
        snprintf(buffer, bufferSize, "%ld.%ld", (long)intPart, (long)fracPart);
    }
}

static void ItemValue_ToDisplayString(const MenuItem_t *item, char *buffer, uint32_t bufferSize)
{
    if ((item == NULL) || (buffer == NULL) || (bufferSize == 0U))
    {
        return;
    }

    Value_ToStringScaled(item->value,
                         item->displayScale,
                         item->displayDecimals,
                         buffer,
                         bufferSize);
}

static void StepValue_ToDisplayString(const MenuItem_t *item, int32_t step, char *buffer, uint32_t bufferSize)
{
    if ((item == NULL) || (buffer == NULL) || (bufferSize == 0U))
    {
        return;
    }

    Value_ToStringScaled(step,
                         item->displayScale,
                         item->displayDecimals,
                         buffer,
                         bufferSize);
}

static void Clamp_ItemValue(MenuItem_t *item)
{
    if (item == NULL)
    {
        return;
    }

    if ((item->type == ITEM_TYPE_ACTION_VIEW) || (item->type == ITEM_TYPE_ACTION_EXIT))
    {
        return;
    }

    if (item->value < item->minValue)
    {
        item->value = item->minValue;
    }
    else if (item->value > item->maxValue)
    {
        item->value = item->maxValue;
    }
}

static void NumericItem_ChangeValue(uint8_t itemIndex, int8_t direction)
{
    MenuItem_t *item;
    int32_t step;
    int32_t newValue;

    if (itemIndex >= MENU_ITEM_COUNT)
    {
        return;
    }

    item = &MenuItems[itemIndex];

    if (item->type != ITEM_TYPE_NUMERIC)
    {
        return;
    }

    if (item->stepCount == 0U)
    {
        return;
    }

    if (EditStepIndex >= item->stepCount)
    {
        EditStepIndex = 0U;
    }

    step = item->steps[EditStepIndex];
    if (step <= 0)
    {
        return;
    }

    if (direction > 0)
    {
        newValue = item->value + step;
    }
    else
    {
        newValue = item->value - step;
    }

    if (newValue < item->minValue)
    {
        newValue = item->minValue;
    }
    else if (newValue > item->maxValue)
    {
        newValue = item->maxValue;
    }

    if (newValue != item->value)
    {
        item->value = newValue;
        DisplayNeedsUpdate = 1U;
        Request_Save();
    }
}

static void ListItem_ChangeValue(uint8_t itemIndex, int8_t direction)
{
    MenuItem_t *item;
    int32_t newValue;

    if (itemIndex >= MENU_ITEM_COUNT)
    {
        return;
    }

    item = &MenuItems[itemIndex];

    if (item->type != ITEM_TYPE_LIST)
    {
        return;
    }

    newValue = item->value;

    if (direction > 0)
    {
        if (newValue < item->maxValue)
        {
            newValue++;
        }
        else
        {
            newValue = item->minValue;
        }
    }
    else if (direction < 0)
    {
        if (newValue > item->minValue)
        {
            newValue--;
        }
        else
        {
            newValue = item->maxValue;
        }
    }

    if (newValue != item->value)
    {
        item->value = newValue;
        DisplayNeedsUpdate = 1U;
        Request_Save();
    }
}

static void Menu_Move(int8_t direction)
{
    if (direction > 0)
    {
        if (MenuSelected < (MENU_ITEM_COUNT - 1U))
        {
            MenuSelected++;
        }
        else
        {
            MenuSelected = 0U;
        }
    }
    else if (direction < 0)
    {
        if (MenuSelected > 0U)
        {
            MenuSelected--;
        }
        else
        {
            MenuSelected = MENU_ITEM_COUNT - 1U;
        }
    }

    if (MenuSelected < MenuTopItem)
    {
        MenuTopItem = MenuSelected;
    }
    else if (MenuSelected >= (MenuTopItem + LCD_ROWS))
    {
        MenuTopItem = MenuSelected - (LCD_ROWS - 1U);
    }

    DisplayNeedsUpdate = 1U;
}

static void Menu_Select(void)
{
    EditItemIndex = MenuSelected;
    EditStepIndex = 0U;

    Beeper_Start(BEEPER_CLICK_TIME);

    if (MenuItems[EditItemIndex].type == ITEM_TYPE_NUMERIC)
    {
        UiMode = UI_MODE_EDIT_NUMERIC;
    }
    else if (MenuItems[EditItemIndex].type == ITEM_TYPE_LIST)
    {
        UiMode = UI_MODE_EDIT_LIST;
    }
    else if (MenuItems[EditItemIndex].type == ITEM_TYPE_ACTION_VIEW)
    {
        UiMode = UI_MODE_VIEW_ANGLE;
        LastDisplayedAngle = -9999.0f;
    }
    else if (MenuItems[EditItemIndex].type == ITEM_TYPE_ACTION_EXIT)
    {
        UiMode = UI_MODE_HOME;
        LastDisplayedRPM = -9999.0f;
        LastDisplayedPitch = -999999;
        Flush_SaveNow();
    }

    DisplayNeedsUpdate = 1U;
    EncoderButton_Synchronize();
}

static void NumericEdit_NextStepOrExit(void)
{
    MenuItem_t *item;

    item = &MenuItems[EditItemIndex];

    if (item->stepCount == 0U)
    {
        UiMode = UI_MODE_MENU;
        Flush_SaveNow();
        DisplayNeedsUpdate = 1U;
        EncoderButton_Synchronize();
        return;
    }

    EditStepIndex++;

    if (EditStepIndex >= item->stepCount)
    {
        EditStepIndex = 0U;
        UiMode = UI_MODE_MENU;
        Flush_SaveNow();
    }

    Beeper_Start(BEEPER_CLICK_TIME);
    DisplayNeedsUpdate = 1U;
    EncoderButton_Synchronize();
}

static void ListEdit_Exit(void)
{
    Beeper_Start(BEEPER_CLICK_TIME);
    UiMode = UI_MODE_MENU;
    Flush_SaveNow();
    DisplayNeedsUpdate = 1U;
    EncoderButton_Synchronize();
}

static void AngleView_Exit(void)
{
    Beeper_Start(BEEPER_CLICK_TIME);
    UiMode = UI_MODE_MENU;
    DisplayNeedsUpdate = 1U;
    EncoderButton_Synchronize();
}

static void Home_Draw(void)
{
    char line[32];
    char pitchStr[16];

    LCD_WriteLine(0, "==== DASHBOARD ====");

    snprintf(line, sizeof(line), "RPM  : %.1f", CurrentRPM);
    LCD_WriteLine(1, line);

    ItemValue_ToDisplayString(&MenuItems[MENU_IDX_THREAD_PITCH], pitchStr, sizeof(pitchStr));
    snprintf(line, sizeof(line), "Pitch: %s mm", pitchStr);
    LCD_WriteLine(2, line);

    LCD_WriteLine(3, "Click: Open Menu");

    LastDisplayedRPM = CurrentRPM;
    LastDisplayedPitch = MenuItems[MENU_IDX_THREAD_PITCH].value;
}

static void Menu_Draw(void)
{
    char line[32];
    uint8_t row;
    uint8_t itemIndex;

    for (row = 0U; row < LCD_ROWS; row++)
    {
        itemIndex = MenuTopItem + row;

        if (itemIndex < MENU_ITEM_COUNT)
        {
            snprintf(line,
                     sizeof(line),
                     "%c %-18.18s",
                     (itemIndex == MenuSelected) ? '>' : ' ',
                     MenuItems[itemIndex].name);
            LCD_WriteLine(row, line);
        }
        else
        {
            LCD_WriteLine(row, "");
        }
    }
}

static void NumericEdit_Draw(void)
{
    char line[32];
    char valueStr[24];
    char stepStr[24];
    MenuItem_t *item;

    item = &MenuItems[EditItemIndex];

    if (EditStepIndex >= item->stepCount)
    {
        EditStepIndex = 0U;
    }

    ItemValue_ToDisplayString(item, valueStr, sizeof(valueStr));
    StepValue_ToDisplayString(item, item->steps[EditStepIndex], stepStr, sizeof(stepStr));

    LCD_WriteLine(0, item->name);

    snprintf(line, sizeof(line), "Value: %s", valueStr);
    LCD_WriteLine(1, line);

    snprintf(line, sizeof(line), "Step : %s", stepStr);
    LCD_WriteLine(2, line);

    LCD_WriteLine(3, "Click: next/back");
}

static void ListEdit_Draw(void)
{
    MenuItem_t *item;

    item = &MenuItems[EditItemIndex];

    LCD_WriteLine(0, item->name);

    if ((uint32_t)item->value < THREAD_DIR_COUNT)
    {
        LCD_WriteLine(1, ThreadDirNames[item->value]);
    }
    else
    {
        LCD_WriteLine(1, "Unknown");
    }

    LCD_WriteLine(2, "Rotate: change");
    LCD_WriteLine(3, "Click: back");
}

static void AngleView_Draw(void)
{
    char line[32];
    int32_t angleScaled;
    int32_t intPart;
    int32_t fracPart;

    LCD_WriteLine(0, "--- ANGLE MODE ---");

    angleScaled = (int32_t)(CurrentAngle * 100.0f);
    intPart = angleScaled / 100;
    fracPart = angleScaled % 100;
    if (fracPart < 0)
    {
        fracPart = -fracPart;
    }

    snprintf(line, sizeof(line), "Angle: %ld.%02ld deg", (long)intPart, (long)fracPart);
    LCD_WriteLine(1, line);

    snprintf(line, sizeof(line), "Speed: %.1f RPM", CurrentRPM);
    LCD_WriteLine(2, line);

    LCD_WriteLine(3, "Click: back");

    LastDisplayedAngle = CurrentAngle;
    LastDisplayedRPM = CurrentRPM;
}

/* =========================================================
 * Public API
 * ========================================================= */
void Menu_Init(void)
{
    uint8_t i;

    HAL_GPIO_WritePin(BEEPER_GPIO_Port, BEEPER_Pin, BEEPER_INACTIVE_STATE);
    BeeperActive = 0U;
    BeeperOffTime = 0U;

    EncoderPulseLastRawState = HAL_GPIO_ReadPin(BTN_EN1_GPIO_Port, BTN_EN1_Pin);
    EncoderPulseStableState = EncoderPulseLastRawState;
    EncoderPulseLastChangeTime = HAL_GetTick();

    ButtonLastRawState = HAL_GPIO_ReadPin(BTN_ENC_GPIO_Port, BTN_ENC_Pin);
    ButtonStableState = ButtonLastRawState;
    ButtonLastChangeTime = HAL_GetTick();

    UiMode = UI_MODE_HOME;
    DisplayNeedsUpdate = 1U;

    MenuSelected = 0U;
    MenuTopItem = 0U;
    EditItemIndex = 0U;
    EditStepIndex = 0U;

    SavePending = 0U;
    LastLcdUpdateTime = HAL_GetTick();
    LastPositionCalcTime = HAL_GetTick();

    CurrentRPM = 0.0f;
    CurrentAngle = 0.0f;
    LastDisplayedRPM = -9999.0f;
    LastDisplayedAngle = -9999.0f;

    for (i = 0U; i < MENU_ITEM_COUNT; i++)
    {
        Clamp_ItemValue(&MenuItems[i]);
    }

    LCD_Clear();
}

void Menu_Process(void)
{
    int8_t enc;
    uint32_t now = HAL_GetTick();

    Beeper_Process();
    Save_Process();

    /* =========================================================
     * ?????? RPM ? ????? ?? ???? ???? ??????? ???
     * ========================================================= */
    if ((UiMode == UI_MODE_HOME) || (UiMode == UI_MODE_VIEW_ANGLE))
    {
        if ((now - LastPositionCalcTime) >= UI_DATA_REFRESH_INTERVAL_MS)
        {
            float calcRpm = 0.0f;
            float calcAngle = 0.0f;

            /* ??????? ???? ?????? ? ???? ???? ??????? ?? ?? ??? ????? ????? */
            float enc_pulse = Menu_GetValueFloat(MENU_IDX_ENCODER_PULSE);
            float enc_ratio = Menu_GetValueFloat(MENU_IDX_ENCODER_RATIO);

            if (enc_pulse <= 0.0f)
            {
                enc_pulse = (float)DEFAULT_ENCODER_PPR;
            }
            if (enc_ratio <= 0.0f)
            {
                enc_ratio = 1.0f;
            }

            /* ???? ???? ??????? ???? ?? ??? ??? ?????: 200.0 * 3.375 = 675.0 */
            float effective_cpr = enc_pulse * enc_ratio;

            Position_Calculate_RPM_and_Angle(effective_cpr, UI_DATA_REFRESH_INTERVAL_MS, &calcRpm, &calcAngle);

            CurrentRPM = calcRpm;
            CurrentAngle = calcAngle;

            LastPositionCalcTime = now;

            /* ????? ?????? ??????? ??? ??????? ?? ???? LCD */
            if (UiMode == UI_MODE_HOME)
            {
                float diffRpm = CurrentRPM - LastDisplayedRPM;
                if (diffRpm < 0.0f) diffRpm = -diffRpm;

                if ((diffRpm >= 0.5f) || (MenuItems[MENU_IDX_THREAD_PITCH].value != LastDisplayedPitch))
                {
                    DisplayNeedsUpdate = 1U;
                }
            }
            else if (UiMode == UI_MODE_VIEW_ANGLE)
            {
                float diffAngle = CurrentAngle - LastDisplayedAngle;
                if (diffAngle < 0.0f) diffAngle = -diffAngle;

                float diffRpm = CurrentRPM - LastDisplayedRPM;
                if (diffRpm < 0.0f) diffRpm = -diffRpm;

                if ((diffAngle >= 0.2f) || (diffRpm >= 0.5f))
                {
                    DisplayNeedsUpdate = 1U;
                }
            }
        }
    }

    enc = Encoder_Read();

    switch (UiMode)
    {
        case UI_MODE_HOME:
            if (EncoderButton_Clicked() != 0U)
            {
                Beeper_Start(BEEPER_CLICK_TIME);
                UiMode = UI_MODE_MENU;
                DisplayNeedsUpdate = 1U;
                EncoderButton_Synchronize();
            }
            break;

        case UI_MODE_MENU:
            if (enc != 0)
            {
                Menu_Move(enc);
            }

            if (EncoderButton_Clicked() != 0U)
            {
                Menu_Select();
            }
            break;

        case UI_MODE_EDIT_NUMERIC:
            if (enc != 0)
            {
                NumericItem_ChangeValue(EditItemIndex, enc);
            }

            if (EncoderButton_Clicked() != 0U)
            {
                NumericEdit_NextStepOrExit();
            }
            break;

        case UI_MODE_EDIT_LIST:
            if (enc != 0)
            {
                ListItem_ChangeValue(EditItemIndex, enc);
            }

            if (EncoderButton_Clicked() != 0U)
            {
                ListEdit_Exit();
            }
            break;

        case UI_MODE_VIEW_ANGLE:
            if (EncoderButton_Clicked() != 0U)
            {
                AngleView_Exit();
            }
            break;

        default:
            UiMode = UI_MODE_HOME;
            DisplayNeedsUpdate = 1U;
            break;
    }

    /* ??????????? ????? LCD ?? ??? ????????? */
    if (DisplayNeedsUpdate != 0U)
    {
        if ((now - LastLcdUpdateTime) >= LCD_REFRESH_INTERVAL_MS)
        {
            LastLcdUpdateTime = now;

            switch (UiMode)
            {
                case UI_MODE_HOME:
                    Home_Draw();
                    break;

                case UI_MODE_MENU:
                    Menu_Draw();
                    break;

                case UI_MODE_EDIT_NUMERIC:
                    NumericEdit_Draw();
                    break;

                case UI_MODE_EDIT_LIST:
                    ListEdit_Draw();
                    break;

                case UI_MODE_VIEW_ANGLE:
                    AngleView_Draw();
                    break;

                default:
                    Home_Draw();
                    break;
            }

            DisplayNeedsUpdate = 0U;
        }
    }
}

void Menu_SetCurrentRPM(float rpm)
{
    CurrentRPM = rpm;
}

float Menu_GetCurrentRPM(void)
{
    return CurrentRPM;
}

void Menu_SetCurrentAngle(float angle)
{
    CurrentAngle = angle;
}

float Menu_GetCurrentAngle(void)
{
    return CurrentAngle;
}

int32_t Menu_GetValue(uint8_t index)
{
    if (index >= MENU_ITEM_COUNT)
    {
        return 0;
    }

    return MenuItems[index].value;
}

float Menu_GetValueFloat(uint8_t index)
{
    if (index >= MENU_ITEM_COUNT)
    {
        return 0.0f;
    }

    if (MenuItems[index].type == ITEM_TYPE_LIST)
    {
        return (float)MenuItems[index].value;
    }

    return ((float)MenuItems[index].value / (float)MenuItems[index].internalScale);
}

uint8_t Menu_GetThreadDirection(void)
{
    return (uint8_t)MenuItems[MENU_IDX_THREAD_DIRECTION].value;
}

uint8_t Menu_SetValueFromStorage(uint8_t index, int32_t value)
{
    MenuItem_t *item;

    if (index >= MENU_ITEM_COUNT)
    {
        return 0U;
    }

    item = &MenuItems[index];

    if ((item->type == ITEM_TYPE_ACTION_VIEW) || (item->type == ITEM_TYPE_ACTION_EXIT))
    {
        return 0U;
    }

    if (value < item->minValue || value > item->maxValue)
    {
        return 0U;
    }

    item->value = value;
    return 1U;
}

void Menu_LoadDefaults(void)
{
    /* ???????? ?????? ?? ??????? ?? ???? ???? */
}
