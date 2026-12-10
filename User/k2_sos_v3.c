#include "stm32f10x.h"

/* Hardware mapping from the "Zhizhe" (STM32F103ZE) schematic:
 * RGB LED  : R=PB5, G=PB0, B=PB1, active LOW
 * Buzzer   : PA8, active HIGH  <-- verified from the template's own
 *            User\beep\bsp_beep.h:  BEEP(ON) = GPIO_SetBits(),
 *            BEEP(OFF) = GPIO_ResetBits(), init = GPIO_ResetBits()
 * KEY1     : PA0,  pressed = HIGH (external pull-down, floating input)
 * KEY2     : PC13, pressed = HIGH (external pull-down, floating input)
 *
 * K1 : start / stop the seven-color LED
 * K2 : start / stop the SOS buzzer alarm (three short, three long, three short)
 * Both keys toggle independently; stopping K2 silences the buzzer immediately.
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
/* Active HIGH: PA8 high = sound, PA8 low = silent.
 * If your board uses an inverted buzzer, swap these two macros only. */
#define BEEP_ON()        GPIO_SetBits(BEEP_PORT, BEEP_PIN)
#define BEEP_OFF()       GPIO_ResetBits(BEEP_PORT, BEEP_PIN)

#define KEY1_PIN         GPIO_Pin_0
#define KEY1_PORT        GPIOA
#define KEY1_CLK         RCC_APB2Periph_GPIOA
#define KEY2_PIN         GPIO_Pin_13
#define KEY2_PORT        GPIOC
#define KEY2_CLK         RCC_APB2Periph_GPIOC

#define KEY_PRESSED      1
#define KEY_DEBOUNCE_MS  20
#define LED_PERIOD_MS    500

/* SOS = 3 short + 3 long + 3 short.  Unit = 200 ms.
 * short = 200 ms, long = 600 ms, gap between tones in one letter = 200 ms,
 * gap between letters = 600 ms, gap before repeating = 1000 ms.
 */
#define SOS_SHORT_MS     200
#define SOS_LONG_MS      600
#define SOS_TONE_GAP_MS  200
#define SOS_LETTER_GAP_MS 600
#define SOS_REPEAT_GAP_MS 1000

#define SOS_ON           1
#define SOS_OFF          0

typedef struct
{
    uint8_t r;
    uint8_t g;
    uint8_t b;
} RGB_Color_TypeDef;

typedef struct
{
    uint8_t beep;         /* SOS_ON = sound (PA8 high), SOS_OFF = silent */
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

/* Explicit 9 tones: S(...) O(---) S(...). Each tone is followed by its gap. */
static const SOS_Step_TypeDef sos_steps[] =
{
    /* S : three short */
    {SOS_ON, SOS_SHORT_MS},   {SOS_OFF, SOS_TONE_GAP_MS},
    {SOS_ON, SOS_SHORT_MS},   {SOS_OFF, SOS_TONE_GAP_MS},
    {SOS_ON, SOS_SHORT_MS},   {SOS_OFF, SOS_LETTER_GAP_MS},
    /* O : three long */
    {SOS_ON, SOS_LONG_MS},    {SOS_OFF, SOS_TONE_GAP_MS},
    {SOS_ON, SOS_LONG_MS},    {SOS_OFF, SOS_TONE_GAP_MS},
    {SOS_ON, SOS_LONG_MS},    {SOS_OFF, SOS_LETTER_GAP_MS},
    /* S : three short */
    {SOS_ON, SOS_SHORT_MS},   {SOS_OFF, SOS_TONE_GAP_MS},
    {SOS_ON, SOS_SHORT_MS},   {SOS_OFF, SOS_TONE_GAP_MS},
    {SOS_ON, SOS_SHORT_MS},   {SOS_OFF, SOS_REPEAT_GAP_MS}
};
#define SOS_STEP_COUNT   18U

static volatile uint32_t g_ms_ticks = 0;
static uint8_t  g_led_run = 0;
static uint8_t  g_sos_run = 0;
static uint8_t  g_led_color_index = 0;
static uint32_t g_led_last_change_ms = 0;
static uint16_t g_sos_step = 0;
static uint32_t g_sos_step_start_ms = 0;

static void GPIO_Config(void)
{
    GPIO_InitTypeDef gpio;

    RCC_APB2PeriphClockCmd(LED_CLK | BEEP_CLK | KEY1_CLK | KEY2_CLK, ENABLE);

    /* RGB LED: push-pull output; high = off */
    gpio.GPIO_Pin = LED_ALL_PINS;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(LED_PORT, &gpio);
    GPIO_SetBits(LED_PORT, LED_ALL_PINS);

    /* Buzzer: push-pull output; low = silent (active HIGH) */
    gpio.GPIO_Pin = BEEP_PIN;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(BEEP_PORT, &gpio);
    BEEP_OFF();                 /* ensure the buzzer is silent at power-on */

    /* Keys: external pull-down + RC filter, so floating input is correct */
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

static void LED_SetColor(uint8_t r, uint8_t g, uint8_t b)
{
    if (r != 0) { GPIO_ResetBits(LED_PORT, LED_R_PIN); }
    else        { GPIO_SetBits(LED_PORT, LED_R_PIN);   }

    if (g != 0) { GPIO_ResetBits(LED_PORT, LED_G_PIN); }
    else        { GPIO_SetBits(LED_PORT, LED_G_PIN);   }

    if (b != 0) { GPIO_ResetBits(LED_PORT, LED_B_PIN); }
    else        { GPIO_SetBits(LED_PORT, LED_B_PIN);   }
}

/* Returns 1 exactly once per key press, after 20 ms debounce */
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
        /* Start at once with the first short tone */
        g_sos_step = 0;
        g_sos_step_start_ms = millis();
        BEEP_ON();
    }
    else
    {
        /* Stop immediately and keep it silent */
        BEEP_OFF();
        g_sos_step = 0;
    }
}

static void Task_Update(void)
{
    uint32_t now = millis();

    /* K1: seven-color LED */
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
    else
    {
        LED_AllOff();
    }

    /* K2: SOS alarm on the buzzer only */
    if (g_sos_run != 0)
    {
        if ((now - g_sos_step_start_ms) >= sos_steps[g_sos_step].duration_ms)
        {
            g_sos_step_start_ms = now;
            g_sos_step++;
            if (g_sos_step >= SOS_STEP_COUNT)
            {
                g_sos_step = 0;
            }
        }

        if (sos_steps[g_sos_step].beep == SOS_ON)
        {
            BEEP_ON();
        }
        else
        {
            BEEP_OFF();
        }
    }
    else
    {
        /* Re-assert silence every loop: K2 really can switch it off */
        BEEP_OFF();
    }
}

int main(void)
{
    Key_State_TypeDef key1 = {KEY1_PORT, KEY1_PIN, 0, 0, 0};
    Key_State_TypeDef key2 = {KEY2_PORT, KEY2_PIN, 0, 0, 0};

    GPIO_Config();

    /* 1 ms SysTick in polling mode; the empty SysTick_Handler is unused */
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
