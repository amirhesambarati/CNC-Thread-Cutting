#include "usart-get-position.h"
#include "uart_usb_bridge.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define UART_POS_BUFFER_SIZE 256
#define LINE_BUFFER_SIZE 100
#define POS_TIMEOUT 50

extern UART_HandleTypeDef huart1;

static uint8_t rx_byte;

static uint8_t uart_buffer[UART_POS_BUFFER_SIZE];
static volatile uint16_t headPOS = 0;
static volatile uint16_t tailPOS = 0;

static char line_buffer[LINE_BUFFER_SIZE];
static uint16_t line_index = 0;

int position = 0;

typedef struct {
    uint8_t busy;
    uint32_t timestamp;
} Request;

Request request = {0};

/* =========================================================
 * ???????? ???? ?? ?????????? (DWT Timer)
 * ========================================================= */
static void DWT_Init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

static inline uint32_t Get_Microseconds(void)
{
    return (DWT->CYCCNT / (SystemCoreClock / 1000000UL));
}

/* =========================================================
 * ???????? ??????? ???? ? ????? ???????
 * ========================================================= */
static float s_calculated_rpm = 0.0f;
static float s_calculated_angle = 0.0f;

static volatile int32_t  s_packet_pos = 0;
static volatile uint32_t s_packet_time_us = 0;
static volatile uint8_t  s_has_new_packet = 0;

static int32_t  s_last_calc_pos = 0;
static uint32_t s_last_calc_time_us = 0;
static uint8_t  s_calc_initialized = 0;

void LogUART(char *msg)
{
    HAL_UART_Transmit(&huart1, (uint8_t*)msg, strlen(msg), 100);
}

void send_request_position(void)
{
    if (!request.busy)
    {
        LogUART("GET_POS\r\n");
        request.busy = 1;
        request.timestamp = HAL_GetTick();
    }
}

void ring_write(uint8_t data)
{
    uint16_t next = (headPOS + 1) % UART_POS_BUFFER_SIZE;

    if (next != tailPOS)
    {
        uart_buffer[headPOS] = data;
        headPOS = next;
    }
}

int ring_read(uint8_t *data)
{
    if (headPOS == tailPOS)
        return 0;

    *data = uart_buffer[tailPOS];
    tailPOS = (tailPOS + 1) % UART_POS_BUFFER_SIZE;

    return 1;
}

void parse_position(char *line)
{
    char *ptr = strstr(line, "POS=");

    if (ptr)
    {
        ptr += 4;
        int parsed_pos = atoi(ptr);

        uint32_t now_us = Get_Microseconds();

        uint32_t primask = __get_PRIMASK();
        __disable_irq();
        position = parsed_pos;
        s_packet_pos = parsed_pos;
        s_packet_time_us = now_us;
        s_has_new_packet = 1;
        if (!primask) __enable_irq();

        request.busy = 0;
    }
}

void process_uart(void)
{
    uint8_t data;

    while (ring_read(&data))
    {
        if (data == '\n')
        {
            line_buffer[line_index] = '\0';
            parse_position(line_buffer);
            line_index = 0;
        }
        else
        {
            if (line_index < LINE_BUFFER_SIZE - 1)
            {
                line_buffer[line_index++] = data;
            }
            else
            {
                line_index = 0;
            }
        }
    }
}

void check_timeout(void)
{
    if (request.busy)
    {
        if (HAL_GetTick() - request.timestamp > POS_TIMEOUT)
        {
            Log("POS time out !\n");
            request.busy = 0;
        }
    }
}

int GetPOS(void)
{
    int val;
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    val = position;
    if (!primask) __enable_irq();
    return val;
}

static int32_t last_cnt = 0;

int32_t Encoder_GetDelta(void)
{
    int32_t cnt = GetPOS();
    int32_t delta = cnt - last_cnt;
    last_cnt = cnt;
    return delta;
}

/* =========================================================
 * ?????? ????? ??????? ??? ? RPM ?? ???? ???? ???????
 * ========================================================= */

/**
 * @brief ?????? ????? ??????? ??? ????? ? RPM
 * @param effective_mechanical_cpr ????? ???????? ???? ?? ?? ??? ??? ????? (Encoder Pulse * Encoder Ratio)
 * @param sample_interval_ms ???? ????? ????????????
 * @param out_rpm ????? ??? ?? ?????
 * @param out_angle ????? ????? ??????? (? ?? ??? ????)
 */
void Position_Calculate_RPM_and_Angle(float effective_mechanical_cpr, 
                                      uint32_t sample_interval_ms, 
                                      float *out_rpm, 
                                      float *out_angle)
{
    (void)sample_interval_ms;

    static uint8_t s_dwt_ready = 0;
    if (!s_dwt_ready)
    {
        DWT_Init();
        s_dwt_ready = 1;
    }

    if (effective_mechanical_cpr <= 0.0001f)
    {
        if (out_rpm)   *out_rpm = 0.0f;
        if (out_angle) *out_angle = 0.0f;
        return;
    }

    int32_t current_pos;
    uint32_t current_time_us;
    uint8_t new_pkt;

    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    current_pos = s_packet_pos;
    current_time_us = s_packet_time_us;
    new_pkt = s_has_new_packet;
    s_has_new_packet = 0;
    if (!primask) __enable_irq();

    /* ?. ?????? ????? ???? ??????? ??? ???????? (0.0 ?? 360.0 ????) */
    float turns = (float)current_pos / effective_mechanical_cpr;
    float angle = fmodf(turns * 360.0f, 360.0f);
    if (angle < 0.0f)
    {
        angle += 360.0f;
    }
    s_calculated_angle = angle;

    /* ?. ?????? RPM ??????? ?? ????? ????????? */
    if (!s_calc_initialized)
    {
        s_last_calc_pos = current_pos;
        s_last_calc_time_us = current_time_us;
        s_calc_initialized = 1;
    }
    else if (new_pkt)
    {
        uint32_t dt_us = current_time_us - s_last_calc_time_us;

        if (dt_us >= 500U)
        {
            int32_t delta_pos = current_pos - s_last_calc_pos;

            float raw_rpm = ((float)delta_pos / effective_mechanical_cpr) * (60000000.0f / (float)dt_us);

            if (raw_rpm < 0.0f)
            {
                raw_rpm = -raw_rpm;
            }

            s_calculated_rpm = (0.7f * raw_rpm) + (0.3f * s_calculated_rpm);

            if (delta_pos == 0)
            {
                s_calculated_rpm = 0.0f;
            }

            s_last_calc_pos = current_pos;
            s_last_calc_time_us = current_time_us;
        }
    }

    if (out_rpm != NULL)
    {
        *out_rpm = s_calculated_rpm;
    }

    if (out_angle != NULL)
    {
        *out_angle = s_calculated_angle;
    }
}

float Position_GetCalculatedRPM(void)
{
    return s_calculated_rpm;
}

float Position_GetCalculatedAngle(void)
{
    return s_calculated_angle;
}
