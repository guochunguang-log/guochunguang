#include "stm32f10x.h"

/* RGB LED on Fire "Zhizhe" (STM32F103ZE) board: active LOW.
 * LED_R = PB5, LED_G = PB0, LED_B = PB1
 */
#define LED_R_GPIO_PIN    GPIO_Pin_5
#define LED_G_GPIO_PIN    GPIO_Pin_0
#define LED_B_GPIO_PIN    GPIO_Pin_1
#define LED_GPIO_PORT     GPIOB
#define LED_GPIO_CLK      RCC_APB2Periph_GPIOB
#define LED_ALL_PINS      (LED_R_GPIO_PIN | LED_G_GPIO_PIN | LED_B_GPIO_PIN)

typedef struct
{
    uint8_t r;
    uint8_t g;
    uint8_t b;
} RGB_Color_TypeDef;

/* Seven colors: red, green, blue, yellow, cyan, magenta, white */
static const RGB_Color_TypeDef rgb_color_table[7] =
{
    {1, 0, 0},
    {0, 1, 0},
    {0, 0, 1},
    {1, 1, 0},
    {0, 1, 1},
    {1, 0, 1},
    {1, 1, 1}
};

/**
  * @brief  Configure GPIOB pins for the RGB LED using the standard peripheral library
  */
static void LED_GPIO_Config(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;

    RCC_APB2PeriphClockCmd(LED_GPIO_CLK, ENABLE);

    GPIO_InitStructure.GPIO_Pin = LED_ALL_PINS;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(LED_GPIO_PORT, &GPIO_InitStructure);

    /* All LED cathodes high => all colors off */
    GPIO_SetBits(LED_GPIO_PORT, LED_ALL_PINS);
}

/**
  * @brief  Set one RGB color; 1 = light on (pin low), 0 = light off (pin high)
  */
static void LED_SetColor(uint8_t r, uint8_t g, uint8_t b)
{
    if (r != 0)
    {
        GPIO_ResetBits(LED_GPIO_PORT, LED_R_GPIO_PIN);
    }
    else
    {
        GPIO_SetBits(LED_GPIO_PORT, LED_R_GPIO_PIN);
    }

    if (g != 0)
    {
        GPIO_ResetBits(LED_GPIO_PORT, LED_G_GPIO_PIN);
    }
    else
    {
        GPIO_SetBits(LED_GPIO_PORT, LED_G_GPIO_PIN);
    }

    if (b != 0)
    {
        GPIO_ResetBits(LED_GPIO_PORT, LED_B_GPIO_PIN);
    }
    else
    {
        GPIO_SetBits(LED_GPIO_PORT, LED_B_GPIO_PIN);
    }
}

/**
  * @brief  Millisecond delay based on SysTick (configured by CMSIS)
  */
static void Delay_ms(uint32_t ms)
{
    while (ms != 0)
    {
        if ((SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) != 0)
        {
            ms--;
        }
    }
}

/**
  * @brief  Main function: cycle through seven RGB colors
  */
int main(void)
{
    uint8_t index = 0;

    LED_GPIO_Config();

    /* 1 ms SysTick, polling mode (the default SysTick_Handler stays empty) */
    if (SysTick_Config(SystemCoreClock / 1000) != 0)
    {
        while (1);
    }
    SysTick->CTRL &= ~SysTick_CTRL_TICKINT_Msk;

    while (1)
    {
        LED_SetColor(rgb_color_table[index].r,
                     rgb_color_table[index].g,
                     rgb_color_table[index].b);
        Delay_ms(500);

        index++;
        if (index >= 7)
        {
            index = 0;
        }
    }
}

/*********************************************END OF FILE**********************/
