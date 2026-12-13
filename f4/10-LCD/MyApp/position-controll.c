#include "position-controll.h"
#include "time.h"
#include "usart-get-position.h"
#include "Queue.h"
#include "menu.h"
#include "uart_usb_bridge.h"

#include <stdint.h>

/* ============================================================================
 * Configuration
 * ========================================================================== */

#define ENCODER_POLL_PERIOD_US   1000U
#define DEFAULT_TARGET_AXIS      'z'

/*
 * ??? ?????? ??? ?? ??????? fixed-point ????? ??????:
 * ????:
 *   1.000 => 1000
 *   2.500 => 2500
 *
 * ??? ??? ?????? ??? integer ????? ?????? ??? ?? 1 ?????.
 */
#define MENU_VALUE_SCALE         1000ULL

/*
 * Menu index mapping
 */
#define MENU_INDEX_GAM_RESVEH        0U
#define MENU_INDEX_MOTOR_SPEED       1U
#define MENU_INDEX_ENCODER_PULSE     2U
#define MENU_INDEX_ENCODER_RATIO     3U
#define MENU_INDEX_MICROSTEPPING     4U
#define MENU_INDEX_MOTOR_PULSE       5U
#define MENU_INDEX_GAM_PITCH         6U

/* ============================================================================
 * Local state
 * ========================================================================== */

static uint32_t last_poll_time = 0U;
static int32_t  last_encoder_pos = 0;
static uint8_t  is_initialized = 0U;

static char g_target_axis = DEFAULT_TARGET_AXIS;

/*
 * remainder ????? step:
 * ?????:
 *   steps = (abs_diff * numerator + remainder) / denominator
 *   remainder = (abs_diff * numerator + remainder) % denominator
 */
static uint64_t g_step_remainder = 0ULL;

/*
 * ???? ????? ????? ?????????? ?????
 */
static uint32_t g_prev_gam_resveh          = 0U;
static uint32_t g_prev_encoder_pulse       = 0U;
static uint32_t g_prev_encoder_ratio       = 0U;
static uint32_t g_prev_microstepping_ratio = 0U;
static uint32_t g_prev_motor_pulse         = 0U;
static uint32_t g_prev_gam_pitch           = 0U;

/* ============================================================================
 * Helpers
 * ========================================================================== */

static uint32_t PositionControl_GetMenuValueU32(uint8_t index)
{
    return (uint32_t)Menu_GetValue(index);
}

static uint64_t PositionControl_AbsI32ToU64(int32_t value)
{
    if (value < 0)
    {
        return (uint64_t)(-(int64_t)value);
    }
    return (uint64_t)value;
}

static uint8_t PositionControl_SafeMulU64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (out == 0)
    {
        return 0U;
    }

    if ((a != 0ULL) && (b > (UINT64_MAX / a)))
    {
        return 0U;
    }

    *out = a * b;
    return 1U;
}

static uint8_t PositionControl_SafeAddU64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (out == 0)
    {
        return 0U;
    }

    if (a > (UINT64_MAX - b))
    {
        return 0U;
    }

    *out = a + b;
    return 1U;
}

/**
 * @brief ??? ?????????? ????? ??? ??? ?????? remainder ???? ??????
 */
static void PositionControl_CheckAndResetRemainderOnConfigChange(void)
{
    uint32_t gam_resveh          = PositionControl_GetMenuValueU32(MENU_INDEX_GAM_RESVEH);
    uint32_t encoder_pulse       = PositionControl_GetMenuValueU32(MENU_INDEX_ENCODER_PULSE);
    uint32_t encoder_ratio       = PositionControl_GetMenuValueU32(MENU_INDEX_ENCODER_RATIO);
    uint32_t microstepping_ratio = PositionControl_GetMenuValueU32(MENU_INDEX_MICROSTEPPING);
    uint32_t motor_pulse         = PositionControl_GetMenuValueU32(MENU_INDEX_MOTOR_PULSE);
    uint32_t gam_pitch           = PositionControl_GetMenuValueU32(MENU_INDEX_GAM_PITCH);

    if ((gam_resveh          != g_prev_gam_resveh) ||
        (encoder_pulse       != g_prev_encoder_pulse) ||
        (encoder_ratio       != g_prev_encoder_ratio) ||
        (microstepping_ratio != g_prev_microstepping_ratio) ||
        (motor_pulse         != g_prev_motor_pulse) ||
        (gam_pitch           != g_prev_gam_pitch))
    {
        g_step_remainder = 0ULL;

        g_prev_gam_resveh          = gam_resveh;
        g_prev_encoder_pulse       = encoder_pulse;
        g_prev_encoder_ratio       = encoder_ratio;
        g_prev_microstepping_ratio = microstepping_ratio;
        g_prev_motor_pulse         = motor_pulse;
        g_prev_gam_pitch           = gam_pitch;
    }
}

/**
 * @brief ?????? ????? ????? step ?? ??? ??????????
 *
 * ??? speed ?? fixed-point ????:
 *   speed_real = speed_raw / MENU_VALUE_SCALE
 * ?????:
 *   interval_us = 1000000 / speed_real
 *               = (1000000 * MENU_VALUE_SCALE) / speed_raw
 */
static uint32_t PositionControl_GetStepIntervalUs(void)
{
    uint32_t motor_speed_raw;
    uint64_t dividend;
    uint64_t interval_us_u64;

    motor_speed_raw = PositionControl_GetMenuValueU32(MENU_INDEX_MOTOR_SPEED);

    if (motor_speed_raw == 0U)
    {
        return 100U;
    }

    dividend = 1000000ULL * MENU_VALUE_SCALE;
    interval_us_u64 = dividend / (uint64_t)motor_speed_raw;

    if (interval_us_u64 == 0ULL)
    {
        interval_us_u64 = 1ULL;
    }

    if (interval_us_u64 > 0xFFFFFFFFULL)
    {
        interval_us_u64 = 0xFFFFFFFFULL;
    }

    return (uint32_t)interval_us_u64;
}

/**
 * @brief ?????? ???? ?????:
 *
 * steps = encoder_diff * numerator / denominator
 *
 * numerator   = gam_resveh * motor_pulse * microstepping_ratio
 * denominator = encoder_pulse * encoder_ratio * gam_pitch
 *
 * ??? ??? ????????? ?? ?? scale ????? ??????
 * scale ?? ?? ???? ? ???? ?????? ?? ???? ???????.
 */
static uint8_t PositionControl_GetConversionRatio(uint64_t *numerator, uint64_t *denominator)
{
    uint32_t gam_resveh;
    uint32_t encoder_pulse;
    uint32_t encoder_ratio;
    uint32_t microstepping_ratio;
    uint32_t motor_pulse;
    uint32_t gam_pitch;

    uint64_t temp1, temp2;

    if ((numerator == 0) || (denominator == 0))
    {
        return 0U;
    }

    gam_resveh          = PositionControl_GetMenuValueU32(MENU_INDEX_GAM_RESVEH);
    encoder_pulse       = PositionControl_GetMenuValueU32(MENU_INDEX_ENCODER_PULSE);
    encoder_ratio       = PositionControl_GetMenuValueU32(MENU_INDEX_ENCODER_RATIO);
    microstepping_ratio = PositionControl_GetMenuValueU32(MENU_INDEX_MICROSTEPPING);
    motor_pulse         = PositionControl_GetMenuValueU32(MENU_INDEX_MOTOR_PULSE);
    gam_pitch           = PositionControl_GetMenuValueU32(MENU_INDEX_GAM_PITCH);

    if ((gam_resveh == 0U) ||
        (encoder_pulse == 0U) ||
        (encoder_ratio == 0U) ||
        (microstepping_ratio == 0U) ||
        (motor_pulse == 0U) ||
        (gam_pitch == 0U))
    {
        return 0U;
    }

    if (!PositionControl_SafeMulU64((uint64_t)gam_resveh, (uint64_t)motor_pulse, &temp1))
    {
        return 0U;
    }

    if (!PositionControl_SafeMulU64(temp1, (uint64_t)microstepping_ratio, numerator))
    {
        return 0U;
    }

    if (!PositionControl_SafeMulU64((uint64_t)encoder_pulse, (uint64_t)encoder_ratio, &temp2))
    {
        return 0U;
    }

    if (!PositionControl_SafeMulU64(temp2, (uint64_t)gam_pitch, denominator))
    {
        return 0U;
    }

    if (*denominator == 0ULL)
    {
        return 0U;
    }

    return 1U;
}

/**
 * @brief ????? ?????? encoder ?? step ?? integer math
 *
 * ??? ???? remainder ?? ?????? commit ???????.
 * remainder ???? ?? ???? out_new_remainder ????????? ??????.
 */
static uint8_t PositionControl_ConvertEncoderDiffToSteps(
    int32_t diff_steps,
    uint64_t current_remainder,
    uint32_t *out_steps,
    uint64_t *out_new_remainder)
{
    uint64_t numerator;
    uint64_t denominator;
    uint64_t abs_diff;
    uint64_t product;
    uint64_t total;

    if ((out_steps == 0) || (out_new_remainder == 0))
    {
        return 0U;
    }

    *out_steps = 0U;
    *out_new_remainder = current_remainder;

    if (diff_steps == 0)
    {
        return 1U;
    }

    if (!PositionControl_GetConversionRatio(&numerator, &denominator))
    {
        return 0U;
    }

    abs_diff = PositionControl_AbsI32ToU64(diff_steps);

    if (!PositionControl_SafeMulU64(abs_diff, numerator, &product))
    {
        return 0U;
    }

    if (!PositionControl_SafeAddU64(product, current_remainder, &total))
    {
        return 0U;
    }

    *out_steps = (uint32_t)(total / denominator);
    *out_new_remainder = total % denominator;

    return 1U;
}

/* ============================================================================
 * Public API
 * ========================================================================== */

void PositionControl_Init(void)
{
    last_encoder_pos = GetPOS();
    last_poll_time = micros();
    g_step_remainder = 0ULL;
    is_initialized = 1U;

    g_prev_gam_resveh          = PositionControl_GetMenuValueU32(MENU_INDEX_GAM_RESVEH);
    g_prev_encoder_pulse       = PositionControl_GetMenuValueU32(MENU_INDEX_ENCODER_PULSE);
    g_prev_encoder_ratio       = PositionControl_GetMenuValueU32(MENU_INDEX_ENCODER_RATIO);
    g_prev_microstepping_ratio = PositionControl_GetMenuValueU32(MENU_INDEX_MICROSTEPPING);
    g_prev_motor_pulse         = PositionControl_GetMenuValueU32(MENU_INDEX_MOTOR_PULSE);
    g_prev_gam_pitch           = PositionControl_GetMenuValueU32(MENU_INDEX_GAM_PITCH);
}

void PositionControl_SetAxis(char axis)
{
    g_target_axis = axis;
}

void Stepper_PID_Task(void)
{
    uint32_t now;
    int32_t current_encoder_pos;
    int32_t diff_steps;

    uint32_t steps_to_execute;
    uint64_t new_remainder;

    MoveBlock move;

    if (!is_initialized)
    {
        PositionControl_Init();
        return;
    }

    now = micros();

    if ((uint32_t)(now - last_poll_time) < ENCODER_POLL_PERIOD_US)
    {
        return;
    }

    PositionControl_CheckAndResetRemainderOnConfigChange();

    current_encoder_pos = GetPOS();
    diff_steps = current_encoder_pos - last_encoder_pos;

    if (diff_steps == 0)
    {
        last_poll_time = now;
        return;
    }

    if (!PositionControl_ConvertEncoderDiffToSteps(
            diff_steps,
            g_step_remainder,
            &steps_to_execute,
            &new_remainder))
    {
        Log("Position conversion error\r\n");
        last_poll_time = now;
        return;
    }

    /*
     * ??? diff ???? ??? ??? ???? ?? 1 step ???? ???????
     * ???? position ? remainder ?? commit ????
     * ?? ???? diff ?????? ????? ????.
     */
    if (steps_to_execute == 0U)
    {
        g_step_remainder = new_remainder;
        last_encoder_pos = current_encoder_pos;
        last_poll_time = now;
        return;
    }

    move.axis = g_target_axis;
    move.step_interval = PositionControl_GetStepIntervalUs();
		
//    move.direction = (diff_steps > 0) ? 0U : 1U;
		    uint8_t thread_dir = Menu_GetThreadDirection();

    if (thread_dir == THREAD_DIR_LEFT)
    {
        move.direction = (diff_steps > 0) ? 1U : 0U;
    }
    else
    {
        move.direction = (diff_steps > 0) ? 0U : 1U;
    }
		
    move.steps = steps_to_execute;

    if (Queue_Push(&move))
    {
        /*
         * ??? ???? queue ???? ??? commit ??
         */
        g_step_remainder = new_remainder;
        last_encoder_pos = current_encoder_pos;
        last_poll_time = now;
    }
    else
    {
        /*
         * ??? queue ?? ????:
         * - last_encoder_pos ????? ???????
         * - remainder ????? ???????
         * ?? ???? diff ????? ?????? ???? ?????? ???
         */
        Log("Queue Full - Retrying next cycle...\r\n");
    }
}

uint32_t PositionControl_GetMenuValue(uint8_t index)
{
    return PositionControl_GetMenuValueU32(index);
}
