#include "stm32f10x.h"

/* Hardware mapping from the "Zhizhe" (STM32F103ZE) schematic:
 * RGB LED  : R=PB5, G=PB0, B=PB1, active LOW
 * Buzzer   : PA8, active HIGH
 * KEY1     : PA0, pressed = HIGH (external pull-down, floating input)
 * KEY2     : PC13, pressed = HIGH (external pull-down, floating input)
 */
#define LED_R_PIN        GPIO_Pin_5
#define LED_G_PIN        GPIO_Pin_0
#define LED_B_PIN        GPIO_Pin_1
#define LED_PORT         GPIOB
#define LED_CLK          RCC_APB2Periph_GPIOB
#define LED_ALL_PINS     (LED_R_PIN | LED_G_PIN | LED_B_PIN)

#define BEEP_PIN         GPIO_Pin_8
#define BEEP_PORT        GPIOA
#define BEEP_CLK         RCC_APB2Periph_GPIOA

#define KEY1_PIN         GPIO_Pin_0
#define KEY1_PORT        GPIOA
#define KEY1_CLK         RCC_APB2Periph_GPIOA
#define KEY2_PIN         GPIO_Pin_13
#define KEY2_PORT        GPIOC
#define KEY2_CLK         RCC_APB2Periph_GPIOC

#define KEY_PRESSED      1
#define KEY_DEBOUNCE_MS  20
#define LED_PERIOD_MS    500

/* Morse timing: unit = 200 ms, dot = 1 unit, dash = 3 units */
#define SOS_UNIT_MS      200
#define SOS_DOT_MS       SOS_UNIT_MS
#define SOS_DASH_MS      (3 * SOS_UNIT_MS)
#define SOS_INTRA_GAP_MS SOS_UNIT_MS
#define SOS_LETTER_GAP_MS (3 * SOS_UNIT_MS)
#define SOS_WORD_GAP_MS  (7 * SOS_UNIT_MS)

typedef struct
{
    uint8_t r;
    uint8_t g;
    uint8_t b;
} RGB_Color_TypeDef;

typedef struct
{
    uint8_t beep_on;
    uint16_t duration_ms;
} SOS_Step_TypeDef;

typedef struct
{
    GPIO_TypeDef* port;
    uint16_t pin;
    uint8_t last_raw;
    uint8_t confirmed;
    uint32_t last_change_ms;
} Key_State_TypeDef;

/* Seven colors: red, green, blue, yellow, cyan, magenta, white */
static const RGB_Color_TypeDef led_colors[7] =
{
    {1, 0, 0},
    {0, 1, 0},
    {0, 0, 1},
    {1, 1, 0},
    {0, 1, 1},
    {1, 0, 1},
    {1, 1, 1}
};

/* SOS = ... --- ... : 3 dots, 3 dashes, 3 dots, then repeat after word gap */
static const SOS_Step_TypeDef sos_steps[] =
{
    {1, SOS_DOT_MS},       {0, SOS_INTRA_GAP_MS},
    {1, SOS_DOT_MS},       {0, SOS_INTRA_GAP_MS},
    {1, SOS_DOT_MS},       {0, SOS_LETTER_GAP_MS},
    {1, SOS_DASH_MS},      {0, SOS_INTRA_GAP_MS},
    {1, SOS_DASH_MS},      {0, SOS_INTRA_GAP_MS},
    {1, SOS_DASH_MS},      {0, SOS_LETTER_GAP_MS},
    {1, SOS_DOT_MS},       {0, SOS_INTRA_GAP_MS},
    {1, SOS_DOT_MS},       {0, SOS_INTRA_GAP_MS},
    {1, SOS_DOT_MS},       {0, SOS_WORD_GAP_MS}
};
#define SOS_STEP_COUNT ((uint16_t)(sizeof(sos_steps) / sizeof(sos_steps[0])))

static volatile uint32_t g_ms_ticks = 0;
static uint8_t g_led_run = 0;
static uint8_t g_sos_run = 0;
static uint8_t g_sos_beep_on = 0;
static uint8_t g_led_color_index = 0;
static uint32_t g_led_last_change_ms = 0;
static uint16_t g_sos_step_index = 0;
static uint32_t g_sos_step_start_ms = 0;

static void GPIO_Config(void)
{
    GPIO_InitTypeDef gpio;

    RCC_APB2PeriphClockCmd(LED_CLK | BEEP_CLK | KEY1_CLK | KEY2_CLK, ENABLE);

    /* RGB LED: push-pull output, all off (high level) */
    gpio.GPIO_Pin = LED_ALL_PINS;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(LED_PORT, &gpio);
    GPIO_SetBits(LED_PORT, LED_ALL_PINS);

    /* Buzzer: push-pull output, off (low level) */
    gpio.GPIO_Pin = BEEP_PIN;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(BEEP_PORT, &gpio);
    GPIO_ResetBits(BEEP_PORT, BEEP_PIN);

    /* Keys: external pull-down + RC filter, so use floating input */
    gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Pin = KEY1_PIN;
    GPIO_Init(KEY1_PORT, &gpio);
    gpio.GPIO_Pin = KEY2_PIN;
    GPIO_Init(KEY2_PORT, &gpio);
}

static void Time_Update(void)
{
    if ((SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) != 0)
    {
        g_ms_ticks++;
    }
}

static uint32_t millis(void)
{
    return g_ms_ticks;
}

static void LED_AllOff(void)
{
    GPIO_SetBits(LED_PORT, LED_ALL_PINS);
}

static void LED_RedOn(void)
{
    GPIO_ResetBits(LED_PORT, LED_R_PIN);
    GPIO_SetBits(LED_PORT, LED_G_PIN | LED_B_PIN);
}

static void LED_SetColor(uint8_t r, uint8_t g, uint8_t b)
{
    if (r != 0)
    {
        GPIO_ResetBits(LED_PORT, LED_R_PIN);
    }
    else
    {
        GPIO_SetBits(LED_PORT, LED_R_PIN);
    }

    if (g != 0)
    {
        GPIO_ResetBits(LED_PORT, LED_G_PIN);
    }
    else
    {
        GPIO_SetBits(LED_PORT, LED_G_PIN);
    }

    if (b != 0)
    {
        GPIO_ResetBits(LED_PORT, LED_B_PIN);
    }
    else
    {
        GPIO_SetBits(LED_PORT, LED_B_PIN);
    }
}

static void BEEP_On(void)
{
    GPIO_SetBits(BEEP_PORT, BEEP_PIN);
}

static void BEEP_Off(void)
{
    GPIO_ResetBits(BEEP_PORT, BEEP_PIN);
}

/* Returns 1 exactly once when the key is pressed (after debounce) */
static uint8_t Key_Scan(Key_State_TypeDef* key)
{
    uint8_t raw = GPIO_ReadInputDataBit(key->port, key->pin);
    uint8_t event = 0;

    if (raw != key->last_raw)
    {
        key->last_raw = raw;
        key->last_change_ms = millis();
    }

    if (((millis() - key->last_change_ms) >= KEY_DEBOUNCE_MS) &&
        (raw != key->confirmed))
    {
        key->confirmed = raw;
        if (key->confirmed == KEY_PRESSED)
        {
            event = 1;
        }
    }

    return event;
}

static void Toggle_LED_Mode(void)
{
    g_led_run = (uint8_t)!g_led_run;

    if (g_led_run != 0)
    {
        g_led_color_index = 0;
        g_led_last_change_ms = millis();
        LED_SetColor(led_colors[0].r, led_colors[0].g, led_colors[0].b);
    }
    else
    {
        LED_AllOff();
    }
}

static void Toggle_SOS_Mode(void)
{
    g_sos_run = (uint8_t)!g_sos_run;

    if (g_sos_run != 0)
    {
        g_sos_step_index = 0;
        g_sos_step_start_ms = millis();
        g_sos_beep_on = sos_steps[0].beep_on;
        BEEP_On();
        if (g_led_run == 0)
        {
            LED_RedOn();
        }
    }
    else
    {
        g_sos_beep_on = 0;
        g_sos_step_index = 0;
        BEEP_Off();
        if (g_led_run == 0)
        {
            LED_AllOff();
        }
    }
}

/* Non-blocking scheduler: both functions can run independently */
static void Task_Update(void)
{
    uint32_t now = millis();

    /* K1 function: seven-color LED sequence */
    if (g_led_run != 0)
    {
        if ((now - g_led_last_change_ms) >= LED_PERIOD_MS)
        {
            g_led_last_change_ms = now;
            g_led_color_index++;
            if (g_led_color_index >= 7)
            {
                g_led_color_index = 0;
            }
            LED_SetColor(led_colors[g_led_color_index].r,
                         led_colors[g_led_color_index].g,
                         led_colors[g_led_color_index].b);
        }
    }

    /* K2 function: SOS alarm on the buzzer */
    if (g_sos_run != 0)
    {
        if ((now - g_sos_step_start_ms) >= sos_steps[g_sos_step_index].duration_ms)
        {
            g_sos_step_start_ms = now;
            g_sos_step_index++;
            if (g_sos_step_index >= SOS_STEP_COUNT)
            {
                g_sos_step_index = 0;
            }
        }

        g_sos_beep_on = sos_steps[g_sos_step_index].beep_on;
        if (g_sos_beep_on != 0)
        {
            BEEP_On();
        }
        else
        {
            BEEP_Off();
        }

        /* Visual SOS on the RGB LED only when K1 is not using it */
        if (g_led_run == 0)
        {
            if (g_sos_beep_on != 0)
            {
                LED_RedOn();
            }
            else
            {
                LED_AllOff();
            }
        }
    }
    else
    {
        BEEP_Off();
        if (g_led_run == 0)
        {
            LED_AllOff();
        }
    }
}

int main(void)
{
    Key_State_TypeDef key1 = {KEY1_PORT, KEY1_PIN, 0, 0, 0};
    Key_State_TypeDef key2 = {KEY2_PORT, KEY2_PIN, 0, 0, 0};

    GPIO_Config();

    /* 1 ms SysTick in polling mode; the empty SysTick_Handler stays unused */
    if (SysTick_Config(SystemCoreClock / 1000) != 0)
    {
        while (1);
    }
    SysTick->CTRL &= ~SysTick_CTRL_TICKINT_Msk;

    while (1)
    {
        Time_Update();

        if (Key_Scan(&key1) != 0)
        {
            Toggle_LED_Mode();
        }
        if (Key_Scan(&key2) != 0)
        {
            Toggle_SOS_Mode();
        }

        Task_Update();
    }
}

/*********************************************END OF FILE**********************/
