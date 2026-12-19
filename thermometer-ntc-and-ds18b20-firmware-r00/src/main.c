#include "debug.h"
#include <math.h>
#include <stdint.h>
#include <stdbool.h>
#include "figtree_font.h"
#include "figtree_label_font.h"

/*
 * CH32V003J4M6 BREADBOARD THERMOMETER (internal NTC + external DS18B20)
 *
 * Physical pins (SOIC8):
 *
 * Pin 2 = VSS (GND)
 * Pin 3 = PA2 = ADC channel 0
 * Pin 4 = VDD (3.3V or 5V)
 * Pin 5 = PC1 = I2C SDA
 * Pin 6 = PC2 = I2C SCL
 * Pin 8 = SWIO (PD1) and DS18B20 data (PD4) - same pin, two functions
 *
 * Voltage divider (internal temperature):
 *
 * VDD ---- NTC thermistor (10k) ---- PA2 ---- 10k Ohm ---- GND
 *
 * The top of the NTC MUST go to the same VDD that powers the chip:
 * VDD is also the ADC reference, so the reading is ratiometric and
 * does not depend on the exact supply voltage.
 *
 * DS18B20 (external temperature), powered from VDD (no parasite power):
 *
 * VDD ---- 4.7k Ohm ----+---- DS18B20 DQ        DS18B20 VDD -> VDD
 *                       |                       DS18B20 GND -> GND
 *                    Pin 8 (PD4)
 *
 * OLED: SSD1306, 64 x 32 pixels, I2C address 0x3C
 *
 * The OLED alternates between two screens every 5 s:
 *
 *   -> Internal <-       <- External ->
 *      28.5 C               60.3 C
 *
 * Three independent 5 s ticks drive everything (see main()):
 *   - NTC reading (moving average of 10 readings)
 *   - DS18B20 reading (conversion is started, the result is collected
 *     800 ms later without blocking the loop)
 *   - screen swap
 *
 * Pinout: https://www.wch-ic.com/downloads/CH32V003DS0_PDF.html
 */

/* ============================================================
   THERMISTOR
   ============================================================ */

#define NTC_R25_OHM              10000.0f   /* resistance at 25 C */
#define NTC_BETA_K               3940.0f
#define NTC_T25_KELVIN           298.15f
#define KELVIN_OFFSET            273.15f
#define FIXED_RESISTOR_OHM       10000.0f   /* PA2 to GND */

/* Calibration trim in hundredths of a degree: -150 means -1.50 C */
#define TEMPERATURE_OFFSET_CENTI 0

#define ADC_FULL_SCALE           1023U      /* 10-bit ADC */

/* Readings this close to the rails mean open or shorted sensor */
#define ADC_FAULT_LOW            5U
#define ADC_FAULT_HIGH           1018U

#define MOVING_AVERAGE_SIZE      10
#define TEMPERATURE_INVALID      INT32_MIN


/* ============================================================
   DS18B20 (1-Wire on PD4)
   Datasheet: https://www.analog.com/media/en/technical-documentation/data-sheets/DS18B20.pdf
   ============================================================ */

#define DS18B20_PORT             GPIOD
#define DS18B20_PIN              GPIO_Pin_4

/* ROM and function commands (datasheet, "DS18B20 Function Command Set") */
#define DS18B20_CMD_SKIP_ROM     0xCC       /* only one sensor on the bus */
#define DS18B20_CMD_CONVERT_T    0x44
#define DS18B20_CMD_READ_SCRATCH 0xBE
#define DS18B20_SCRATCHPAD_SIZE  9

/* Calibration trim in hundredths of a degree, like the NTC one above */
#define DS18B20_OFFSET_CENTI     0

/* 12-bit conversion takes 750 ms at most (datasheet, "AC Electrical Characteristics") */
#define DS18B20_CONVERSION_MS    800UL


/* ============================================================
   OLED
   ============================================================ */

#define OLED_ADDRESS             0x3C

#define OLED_WIDTH               64
#define OLED_HEIGHT              32

#define OLED_PAGES               4
#define OLED_COLUMN_OFFSET       32

#define DEGREE_CHAR              '*'        /* drawn as the degree symbol */

/*
 * Screen layout (rows from the top):
 *   0            blank
 *   1 .. 7       "-> Internal <-" / "<- External ->" (label font, 7 rows tall)
 *   8            blank
 *   9 .. 31      big temperature, centred in what is left
 */
#define LABEL_TOP_MARGIN         1
#define LABEL_AREA_HEIGHT        (LABEL_TOP_MARGIN + LABEL_ASCENT + 1)
#define LABEL_ARROW_GAP          2          /* pixels between an arrow and the word */

/* Fine tuning of the big number: +1 moves it one row down, -1 one row up */
#define TEMPERATURE_Y_ADJUST     0


/* ============================================================
   I2C
   ============================================================ */

#define I2C_SPEED                100000UL
#define I2C_TIMEOUT              10000U


/* ============================================================
   TIMING (10 ms SysTick)
   ============================================================ */

#define TICK_PERIOD_MS           10UL

#define NTC_INTERVAL_MS          5000UL
#define DS18B20_INTERVAL_MS      5000UL
#define SCREEN_INTERVAL_MS       5000UL

/*
 * The screen starts on "Internal" together with the first NTC reading and
 * swaps to "External" 5 s later. The DS18B20 starts its first conversion
 * 3.5 s after the NTC reading, so its result (ready 0.8 s later) is
 * already there when "External" appears.
 */
#define DS18B20_FIRST_DELAY_MS   3500UL

#define NTC_TICKS                (NTC_INTERVAL_MS / TICK_PERIOD_MS)
#define DS18B20_TICKS            (DS18B20_INTERVAL_MS / TICK_PERIOD_MS)
#define SCREEN_TICKS             (SCREEN_INTERVAL_MS / TICK_PERIOD_MS)
#define DS18B20_FIRST_TICKS      (DS18B20_FIRST_DELAY_MS / TICK_PERIOD_MS)
#define DS18B20_CONVERSION_TICKS (DS18B20_CONVERSION_MS / TICK_PERIOD_MS)
#define OLED_POWERUP_TICKS       (500UL / TICK_PERIOD_MS)

/* volatile: modified inside an interrupt handler */
static volatile uint32_t systemTicks = 0;

/*
 * WCH "fast interrupt" attribute (needs the WCH GCC toolchain).
 * PFIC chapter: https://www.wch-ic.com/downloads/CH32V003RM_PDF.html
 */
void SysTick_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

void SysTick_Handler(void)
{
    SysTick->SR = 0;    /* clear the compare-match flag */
    systemTicks++;
}

static void tick_init(void)
{
    SysTick->CTLR = 0;
    SysTick->SR   = 0;
    SysTick->CNT  = 0;

    /*
     * Counter runs from HCLK, so 10 ms = HCLK / 100 counts.
     * SysTick chapter: https://www.wch-ic.com/downloads/CH32V003RM_PDF.html
     */
    SysTick->CMP = (SystemCoreClock / (1000UL / TICK_PERIOD_MS)) - 1UL;

    /*
     * WCH spells it "SysTicK_IRQn" (capital K).
     * https://github.com/openwch/ch32v003/blob/main/EVT/EXAM/SRC/Peripheral/inc/ch32v00x.h
     */
    NVIC_EnableIRQ(SysTicK_IRQn);

    /*
     * 0x0F = enable counter, enable IRQ, clock = HCLK, auto-reload.
     * STK_CTLR register: https://www.wch-ic.com/downloads/CH32V003RM_PDF.html
     */
    SysTick->CTLR = 0x0F;
}


/* ============================================================
   OLED FRAMEBUFFER AND FONT (5x7, column data, bit 0 = top)
   ============================================================ */

static uint8_t oledBuffer[OLED_WIDTH * OLED_PAGES];


/* ============================================================
   I2C
   ============================================================ */

static void i2c_init(void)
{
    GPIO_InitTypeDef GPIO_InitStructure = {0};
    I2C_InitTypeDef  I2C_InitStructure  = {0};

    /* https://github.com/openwch/ch32v003/blob/main/EVT/EXAM/SRC/Peripheral/inc/ch32v00x_rcc.h */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOC | RCC_APB2Periph_AFIO, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_I2C1, ENABLE);

    /*
     * PC1 = SDA, PC2 = SCL: alternate function, open drain.
     * https://github.com/openwch/ch32v003/blob/main/EVT/EXAM/SRC/Peripheral/inc/ch32v00x_gpio.h
     */
    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_1 | GPIO_Pin_2;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_AF_OD;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOC, &GPIO_InitStructure);

    /* https://github.com/openwch/ch32v003/blob/main/EVT/EXAM/SRC/Peripheral/inc/ch32v00x_i2c.h */
    I2C_InitStructure.I2C_ClockSpeed          = I2C_SPEED;
    I2C_InitStructure.I2C_Mode                = I2C_Mode_I2C;
    I2C_InitStructure.I2C_DutyCycle           = I2C_DutyCycle_2;
    I2C_InitStructure.I2C_OwnAddress1         = 0x00;
    I2C_InitStructure.I2C_Ack                 = I2C_Ack_Enable;
    I2C_InitStructure.I2C_AcknowledgedAddress = I2C_AcknowledgedAddress_7bit;
    I2C_Init(I2C1, &I2C_InitStructure);

    I2C_Cmd(I2C1, ENABLE);
    I2C_AcknowledgeConfig(I2C1, ENABLE);
}

/*
 * Waits for an I2C master event. Returns 0 on timeout.
 * Events: https://github.com/openwch/ch32v003/blob/main/EVT/EXAM/SRC/Peripheral/inc/ch32v00x_i2c.h
 */
static uint8_t i2c_wait_event(uint32_t event)
{
    uint16_t timeout = I2C_TIMEOUT;

    while (!I2C_CheckEvent(I2C1, event))
    {
        if (--timeout == 0)
            return 0;
    }

    return 1;
}

static void i2c_write(uint8_t address, const uint8_t *data, uint16_t length)
{
    uint16_t timeout = I2C_TIMEOUT;

    while (I2C_GetFlagStatus(I2C1, I2C_FLAG_BUSY))
    {
        if (--timeout == 0)
            return;
    }

    I2C_GenerateSTART(I2C1, ENABLE);

    if (i2c_wait_event(I2C_EVENT_MASTER_MODE_SELECT))
    {
        /* The function expects the 7-bit address already shifted left */
        I2C_Send7bitAddress(I2C1, address << 1, I2C_Direction_Transmitter);

        if (i2c_wait_event(I2C_EVENT_MASTER_TRANSMITTER_MODE_SELECTED))
        {
            for (uint16_t i = 0; i < length; i++)
            {
                I2C_SendData(I2C1, data[i]);

                if (!i2c_wait_event(I2C_EVENT_MASTER_BYTE_TRANSMITTED))
                    break;
            }
        }
    }

    I2C_GenerateSTOP(I2C1, ENABLE);
}


/* ============================================================
   1-WIRE (bit-banged on PD4) AND DS18B20
   Timing: https://www.analog.com/en/resources/technical-articles/1wire-communication-through-software.html
   ============================================================ */

/*
 * PD4 is an open-drain output: writing 0 pulls the line low, writing 1 lets
 * the external 4.7k pull-up raise it. The pin level is always readable from
 * INDR, so the same pin is used to listen to the sensor.
 *
 * Direct register access on purpose: at 4 MHz a call to GPIO_WriteBit()
 * costs several microseconds, which is too much for a 1-Wire time slot.
 * GPIO registers: https://github.com/openwch/ch32v003/blob/main/EVT/EXAM/SRC/Peripheral/inc/ch32v00x.h
 */
#define OW_LOW()      (DS18B20_PORT->BCR  = DS18B20_PIN)                 /* pull line low  */
#define OW_RELEASE()  (DS18B20_PORT->BSHR = DS18B20_PIN)                 /* let it float   */
#define OW_READ()     ((DS18B20_PORT->INDR & DS18B20_PIN) != 0)          /* 1 = line high  */

/*
 * SysTick counts per microsecond = HCLK in MHz. Set once in onewire_init()
 * from SystemCoreClock instead of being hard-coded: the real HCLK depends on
 * platformio.ini AND on RCC_HCLKConfig() in main().
 * RCC chapter (HPRE prescaler): https://www.wch-ic.com/downloads/CH32V003RM_PDF.html
 */
static uint32_t countsPerUs = 4;

static void onewire_init(void)
{
    countsPerUs = SystemCoreClock / 1000000UL;   /* one division, once */
    GPIO_InitTypeDef GPIO_InitStructure = {0};

    RCC_APB2PeriphClockCmd(
        RCC_APB2Periph_GPIOD | RCC_APB2Periph_AFIO,
        ENABLE
    );

    /*
    * PD1 and PD5 share physical pin 8 with PD4: leave both as floating
    * inputs so they don't fight the 1-Wire line (same as the old LED_Init()).
    * https://github.com/openwch/ch32v003/blob/main/EVT/EXAM/SRC/Peripheral/inc/ch32v00x_gpio.h
    */
    GPIO_InitStructure.GPIO_Pin  = GPIO_Pin_1 | GPIO_Pin_5;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOD, &GPIO_InitStructure);

    /* Release the bus before configuring the output */
    OW_RELEASE();

    /* Physical pin 8: PD4, open-drain output */
    GPIO_InitStructure.GPIO_Pin   = DS18B20_PIN;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_Out_OD;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_10MHz;

    GPIO_Init(GPIOD, &GPIO_InitStructure);
}

/*
 * Busy-wait that only READS SysTick->CNT. "start" is taken BEFORE the
 * microseconds are converted to counts, so the cost of that conversion
 * (the core has no hardware multiplier) is part of the wait, not added to it.
 * https://github.com/openwch/ch32v003/blob/main/EVT/EXAM/SRC/Debug/debug.c
 */
static void delay_since(uint32_t start, uint32_t counts)
{
    const uint32_t period = SysTick->CMP + 1UL;

    for (;;)
    {
        uint32_t now     = SysTick->CNT;
        uint32_t elapsed = (now >= start) ? (now - start)
                                          : (now + period - start);

        if (elapsed >= counts)
            return;
    }
}

#define delay_us(us)  do { uint32_t t0 = SysTick->CNT; \
                           delay_since(t0, (us) * countsPerUs); } while (0)

/*
 * An interrupt in the middle of a time slot would stretch it by more than
 * the 1-Wire timing tolerates, so the SysTick interrupt is masked while a
 * byte is on the wire (about 0.6 ms). The compare flag stays pending and the
 * handler runs as soon as it is unmasked, so no tick is lost: the tick
 * period is 10 ms.
 * https://github.com/openwch/ch32v003/blob/main/EVT/EXAM/SRC/Core/core_riscv.h
 */
#define OW_IRQ_OFF()  NVIC_DisableIRQ(SysTicK_IRQn)
#define OW_IRQ_ON()   NVIC_EnableIRQ(SysTicK_IRQn)

/* Reset pulse. Returns 1 if a sensor answered with a presence pulse. */
static uint8_t onewire_reset(void)
{
    OW_LOW();
    delay_us(480);          /* reset pulse: 480 us minimum */

    OW_IRQ_OFF();
    OW_RELEASE();
    delay_us(70);           /* presence pulse starts 15-60 us after release */
    uint8_t present = !OW_READ();   /* the sensor holds the line low */
    OW_IRQ_ON();

    delay_us(410);          /* let the 960 us reset slot finish */

    return present;
}

/* LSB first, one write time slot per bit (about 65 us each) */
static void onewire_write_byte(uint8_t value)
{
    OW_IRQ_OFF();

    for (uint8_t bit = 0; bit < 8; bit++)
    {
        OW_LOW();

        if (value & 0x01)
        {
            delay_us(2);    /* write 1: low for 1-15 us ... */
            OW_RELEASE();
            delay_us(60);   /* ... then release until the slot ends */
        }
        else
        {
            delay_us(60);   /* write 0: low for 60 us ... */
            OW_RELEASE();
            delay_us(5);    /* ... plus recovery */
        }

        value >>= 1;
    }

    OW_IRQ_ON();
}

/*
 * LSB first, one read time slot per bit: pull low for a moment, release,
 * and sample before the 15 us window the sensor holds the bit for.
 */
static uint8_t onewire_read_byte(void)
{
    uint8_t value = 0;

    OW_IRQ_OFF();

    for (uint8_t bit = 0; bit < 8; bit++)
    {
        OW_LOW();
        delay_us(2);        /* low for 1 us minimum */
        OW_RELEASE();
        delay_us(5);        /* sample about 8-11 us after the falling edge (sensor holds the bit ~15 us) */

        if (OW_READ())
            value |= (uint8_t)(1U << bit);

        delay_us(55);       /* finish the slot (60 us minimum) */
    }

    OW_IRQ_ON();

    return value;
}

/*
 * Dallas/Maxim CRC-8 (polynomial x^8 + x^5 + x^4 + 1, reflected = 0x8C).
 * Running it over the 8 data bytes plus the CRC byte gives 0 when all is well.
 * https://www.analog.com/en/resources/technical-articles/understanding-and-using-cyclic-redundancy-checks-with-maxim-1wire-and-ibutton-products.html
 */
static uint8_t onewire_crc8(const uint8_t *data, uint8_t length)
{
    uint8_t crc = 0;

    while (length--)
    {
        uint8_t byte = *data++;

        for (uint8_t i = 0; i < 8; i++)
        {
            uint8_t mix = (crc ^ byte) & 0x01;

            crc >>= 1;

            if (mix)
                crc ^= 0x8C;

            byte >>= 1;
        }
    }

    return crc;
}

/* Starts a temperature conversion. Returns false if no sensor answered. */
static bool ds18b20_start_conversion(void)
{
    if (!onewire_reset())
        return false;

    onewire_write_byte(DS18B20_CMD_SKIP_ROM);
    onewire_write_byte(DS18B20_CMD_CONVERT_T);

    return true;
}

/*
 * Reads the result of the last conversion and returns the temperature in
 * hundredths of a degree Celsius, or TEMPERATURE_INVALID on any fault
 * (no sensor, bus noise, bad CRC).
 */
static int32_t ds18b20_read_temperature(void)
{
    uint8_t scratchpad[DS18B20_SCRATCHPAD_SIZE];

    if (!onewire_reset())
        return TEMPERATURE_INVALID;

    onewire_write_byte(DS18B20_CMD_SKIP_ROM);
    onewire_write_byte(DS18B20_CMD_READ_SCRATCH);

    for (uint8_t i = 0; i < DS18B20_SCRATCHPAD_SIZE; i++)
        scratchpad[i] = onewire_read_byte();

    if (onewire_crc8(scratchpad, DS18B20_SCRATCHPAD_SIZE) != 0)
        return TEMPERATURE_INVALID;

    /*
     * The five low bits of the configuration register (byte 4) are always 1.
     * A line stuck low reads all zeros, which would pass the CRC, so this
     * catches it.
     */
    if ((scratchpad[4] & 0x1F) != 0x1F)
        return TEMPERATURE_INVALID;

    /*
     * Bytes 0 (LSB) and 1 (MSB): signed, 1/16 C per bit.
     * Temperature register format: DS18B20 datasheet, "Temperature Register Format".
     * x/16 C = x*25/4 hundredths of a degree, rounded to nearest.
     */
    int16_t raw   = (int16_t)(((uint16_t)scratchpad[1] << 8) | scratchpad[0]);
    int32_t centi = ((int32_t)raw * 25 + (raw >= 0 ? 2 : -2)) / 4;

    return centi + DS18B20_OFFSET_CENTI;
}


/* ============================================================
   OLED (SSD1306)
   Commands: https://cdn-shop.adafruit.com/datasheets/SSD1306.pdf
   ============================================================ */

static void oled_command(uint8_t command)
{
    uint8_t data[2] = {0x00, command};   /* 0x00 = command control byte */

    i2c_write(OLED_ADDRESS, data, 2);
}

static void oled_init(void)
{
    /* SSD1306 command table: https://cdn-shop.adafruit.com/datasheets/SSD1306.pdf */
    static const uint8_t commands[] =
    {
        0xAE,           /* display off */
        0xD5, 0x80,     /* clock divide */
        0xA8, 0x1F,     /* multiplex ratio: 32 rows */
        0xD3, 0x00,     /* display offset */
        0x40,           /* start line 0 */
        0x8D, 0x14,     /* charge pump on */
        0x20, 0x02,     /* page addressing mode */
        0xA0,           /* segment remap reversed (PCB pins at the bottom) */
        0xC0,           /* COM scan direction reversed */
        // 0xA1,           /* segment remap (PCB pins at the top) */
        // 0xC8,           /* COM scan direction */
        0xDA, 0x12,     /* COM pins configuration */
        0x81, 0x8F,     /* contrast */
        0xD9, 0xF1,     /* pre-charge */
        0xDB, 0x40,     /* VCOMH level */
        0xA4,           /* display follows RAM */
        0xA6,           /* normal (not inverted) */
        0xAF            /* display on */
    };

    for (uint8_t i = 0; i < sizeof(commands); i++)
        oled_command(commands[i]);
}

static void oled_clear(void)
{
    for (uint16_t i = 0; i < sizeof(oledBuffer); i++)
        oledBuffer[i] = 0;
}

static void oled_set_pixel(uint8_t x, uint8_t y)
{
    if (x >= OLED_WIDTH || y >= OLED_HEIGHT)
        return;

    /*
     * Each byte is 8 vertical pixels, organized in pages.
     * GDDRAM section: https://cdn-shop.adafruit.com/datasheets/SSD1306.pdf
     */
    oledBuffer[(y / 8) * OLED_WIDTH + x] |= (1 << (y % 8));
}


/* Finds a glyph in the Figtree bitmap font */
static const FigtreeGlyph *oled_glyph(char character)
{
    for (uint8_t i = 0; i < FIGTREE_GLYPH_COUNT; i++)
    {
        if (figtreeGlyphs[i].character == character)
            return &figtreeGlyphs[i];
    }

    return 0;
}


/* Draws one proportional Figtree character.
   y is the text baseline, not the top position. */
static uint8_t oled_draw_char(uint8_t x, uint8_t y, char character)
{
    const FigtreeGlyph *glyph = oled_glyph(character);

    if (!glyph)
        return 0;

    for (uint8_t row = 0; row < glyph->height; row++)
    {
        int16_t pixelY = (int16_t)y + glyph->y_offset + row;

        if (pixelY < 0 || pixelY >= OLED_HEIGHT)
            continue;

        for (uint8_t column = 0; column < glyph->width; column++)
        {
            uint16_t mask = (uint16_t)1U <<
                            (glyph->width - 1U - column);

            if (glyph->rows[row] & mask)
                oled_set_pixel(x + column, (uint8_t)pixelY);
        }
    }

    return glyph->advance;
}


/* Calculates the complete proportional text width */
static uint8_t oled_text_width(const char *text)
{
    uint16_t width = 0;

    while (*text)
    {
        const FigtreeGlyph *glyph = oled_glyph(*text);

        if (glyph)
            width += glyph->advance;

        text++;
    }

    /*if (width > 0)
        width -= FIGTREE_SPACING;*/

    return (uint8_t)width;
}


/* ------------------------------------------------------------
   Label font (figtree_label_font.h) and arrows
   ------------------------------------------------------------ */

/*
 * Draws a bitmap stored like the font rows: right-aligned, bit
 * (width - 1 - column) is the pixel at that column. y is the TOP row.
 */
static void oled_draw_bitmap(uint8_t x, int16_t y,
                             const uint16_t *rows,
                             uint8_t width, uint8_t height)
{
    for (uint8_t row = 0; row < height; row++)
    {
        int16_t pixelY = y + row;

        if (pixelY < 0 || pixelY >= OLED_HEIGHT)
            continue;

        for (uint8_t column = 0; column < width; column++)
        {
            uint16_t mask = (uint16_t)1U << (width - 1U - column);

            if (rows[row] & mask)
                oled_set_pixel(x + column, (uint8_t)pixelY);
        }
    }
}

static const LabelGlyph *oled_label_glyph(char character)
{
    for (uint8_t i = 0; i < LABEL_GLYPH_COUNT; i++)
    {
        if (labelGlyphs[i].character == character)
            return &labelGlyphs[i];
    }

    return 0;
}

/* Draws one label letter on the given baseline and returns its advance */
static uint8_t oled_draw_label_char(uint8_t x, uint8_t baseline, char character)
{
    const LabelGlyph *glyph = oled_label_glyph(character);

    if (!glyph)
        return 0;

    oled_draw_bitmap(x, (int16_t)baseline + glyph->y_offset,
                     glyph->rows, glyph->width, glyph->height);

    return glyph->advance;
}

/* Width of a label word, without the blank column after the last letter */
static uint8_t oled_label_text_width(const char *text)
{
    uint16_t width = 0;

    while (*text)
    {
        const LabelGlyph *glyph = oled_label_glyph(*text);

        if (glyph)
            width += glyph->advance;

        text++;
    }

    if (width > 0)
        width -= LABEL_LETTER_GAP;

    return (uint8_t)width;
}

/*
 * Top line of the screen, centred as one group:
 *   internal: [->] Internal [<-]     arrows point at the word
 *   external: [<-] External [->]     arrows point away from the word
 */
static void oled_draw_label(bool internal)
{
    const char *word = internal ? "Internal" : "External";

    const uint16_t *leftArrow  = internal ? labelArrowRight : labelArrowLeft;
    const uint16_t *rightArrow = internal ? labelArrowLeft  : labelArrowRight;

    uint8_t wordWidth  = oled_label_text_width(word);
    uint8_t groupWidth = LABEL_ARROW_WIDTH + LABEL_ARROW_GAP
                       + wordWidth
                       + LABEL_ARROW_GAP + LABEL_ARROW_WIDTH;

    uint8_t x        = (groupWidth < OLED_WIDTH) ? (OLED_WIDTH - groupWidth) / 2 : 0;
    uint8_t baseline = LABEL_TOP_MARGIN + LABEL_ASCENT;

    oled_draw_bitmap(x, (int16_t)baseline + LABEL_ARROW_Y_OFFSET,
                     leftArrow, LABEL_ARROW_WIDTH, LABEL_ARROW_HEIGHT);
    x += LABEL_ARROW_WIDTH + LABEL_ARROW_GAP;

    for (const char *c = word; *c; c++)
        x += oled_draw_label_char(x, baseline, *c);

    /* the last letter's trailing gap is already in x, take it back out */
    x -= LABEL_LETTER_GAP;
    x += LABEL_ARROW_GAP;

    oled_draw_bitmap(x, (int16_t)baseline + LABEL_ARROW_Y_OFFSET,
                     rightArrow, LABEL_ARROW_WIDTH, LABEL_ARROW_HEIGHT);
}


/* temperature is in hundredths of a degree: 2537 = 25.37 C */
static void oled_draw_temperature(int32_t temperature)
{
    char text[10];
    uint8_t n = 0;

    if (temperature == TEMPERATURE_INVALID)
    {
        text[n++] = '-';
        text[n++] = '-';
        text[n++] = '.';
        text[n++] = '-';
    }
    else
    {
        /* Round to tenths of a degree */
        int32_t tenths = (temperature + (temperature >= 0 ? 5 : -5)) / 10;

        if (tenths < 0)
        {
            text[n++] = '-';
            tenths = -tenths;
        }

        int32_t whole = tenths / 10;

        if (whole >= 100)
            text[n++] = '0' + (whole / 100) % 10;
        if (whole >= 10)
            text[n++] = '0' + (whole / 10) % 10;
        text[n++] = '0' + whole % 10;

        /* No room for the decimal place at 100 C and above */
        if (whole < 100)
        {
            text[n++] = '.';
            text[n++] = '0' + tenths % 10;
        }
    }

    text[n++] = DEGREE_CHAR;
    text[n++] = 'C';
    text[n]   = '\0';

    uint8_t x = (OLED_WIDTH - oled_text_width(text)) / 2;

    /* Centred vertically in the space below the label */
    int16_t freeRows = OLED_HEIGHT - LABEL_AREA_HEIGHT - FIGTREE_LINE_HEIGHT;

    if (freeRows < 0)
        freeRows = 0;

    uint8_t y = (uint8_t)(LABEL_AREA_HEIGHT + freeRows / 2
                          + FIGTREE_ASCENT + TEMPERATURE_Y_ADJUST);

    for (uint8_t i = 0; i < n; i++)
        x += oled_draw_char(x, y, text[i]);
}

/* One complete screen: label with arrows on top, temperature below */
static void oled_draw_screen(bool internal, int32_t temperature)
{
    oled_draw_label(internal);
    oled_draw_temperature(temperature);
}

static void oled_update(void)
{
    uint8_t packet[OLED_WIDTH + 1];

    packet[0] = 0x40;   /* 0x40 = data control byte */

    for (uint8_t page = 0; page < OLED_PAGES; page++)
    {
        /* Page and column address: https://cdn-shop.adafruit.com/datasheets/SSD1306.pdf */
        oled_command(0xB0 | page);
        oled_command(0x00 | (OLED_COLUMN_OFFSET & 0x0F));
        oled_command(0x10 | (OLED_COLUMN_OFFSET >> 4));

        for (uint8_t column = 0; column < OLED_WIDTH; column++)
            packet[column + 1] = oledBuffer[page * OLED_WIDTH + column];

        i2c_write(OLED_ADDRESS, packet, sizeof(packet));
    }
}


/* ============================================================
   ADC
   ============================================================ */

static void adc_init(void)
{
    GPIO_InitTypeDef GPIO_InitStructure = {0};
    ADC_InitTypeDef  ADC_InitStructure  = {0};

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_ADC1, ENABLE);

    /*
     * ADC clock = HCLK / 8 = 4 MHz / 8 = 0.5 MHz.
     * https://github.com/openwch/ch32v003/blob/main/EVT/EXAM/SRC/Peripheral/inc/ch32v00x_rcc.h
     */
    RCC_ADCCLKConfig(RCC_PCLK2_Div8);

    /* PA2 as analog input */
    GPIO_InitStructure.GPIO_Pin  = GPIO_Pin_2;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_AIN;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    /* https://github.com/openwch/ch32v003/blob/main/EVT/EXAM/SRC/Peripheral/inc/ch32v00x_adc.h */
    ADC_DeInit(ADC1);
    ADC_InitStructure.ADC_Mode               = ADC_Mode_Independent;
    ADC_InitStructure.ADC_ScanConvMode       = DISABLE;
    ADC_InitStructure.ADC_ContinuousConvMode = DISABLE;
    ADC_InitStructure.ADC_ExternalTrigConv   = ADC_ExternalTrigConv_None;
    ADC_InitStructure.ADC_DataAlign          = ADC_DataAlign_Right;
    ADC_InitStructure.ADC_NbrOfChannel       = 1;
    ADC_Init(ADC1, &ADC_InitStructure);

    ADC_Cmd(ADC1, ENABLE);

    /* Calibration: ADC chapter, https://www.wch-ic.com/downloads/CH32V003RM_PDF.html */
    ADC_ResetCalibration(ADC1);
    while (ADC_GetResetCalibrationStatus(ADC1));

    ADC_StartCalibration(ADC1);
    while (ADC_GetCalibrationStatus(ADC1));
}

static uint16_t adc_read(void)
{
    /*
     * Channel 0 = PA2. Long sample time for a stable reading.
     * https://github.com/openwch/ch32v003/blob/main/EVT/EXAM/SRC/Peripheral/inc/ch32v00x_adc.h
     */
    ADC_RegularChannelConfig(ADC1, ADC_Channel_0, 1, ADC_SampleTime_241Cycles);
    ADC_SoftwareStartConvCmd(ADC1, ENABLE);

    while (!ADC_GetFlagStatus(ADC1, ADC_FLAG_EOC));

    return ADC_GetConversionValue(ADC1);
}

/* 8 quick samples to reduce noise inside one reading */
static uint16_t adc_read_average(void)
{
    uint32_t sum = 0;

    for (uint8_t i = 0; i < 8; i++)
        sum += adc_read();

    return (uint16_t)((sum + 4) / 8);
}


/* ============================================================
   MOVING AVERAGE
   https://en.wikipedia.org/wiki/Moving_average#Simple_moving_average
   ============================================================ */

static int32_t averageBuffer[MOVING_AVERAGE_SIZE];
static int32_t averageSum   = 0;
static uint8_t averageIndex = 0;
static uint8_t averageCount = 0;

static void moving_average_reset(void)
{
    averageSum   = 0;
    averageIndex = 0;
    averageCount = 0;
}

/*
 * Adds a sample and returns the average of the last 10.
 * While the window is filling, only the collected samples are used,
 * so the very first reading is already correct.
 */
static int32_t moving_average(int32_t sample)
{
    if (averageCount == MOVING_AVERAGE_SIZE)
        averageSum -= averageBuffer[averageIndex];   /* drop the oldest */
    else
        averageCount++;

    averageBuffer[averageIndex] = sample;
    averageSum += sample;
    averageIndex = (averageIndex + 1) % MOVING_AVERAGE_SIZE;

    /* Round to nearest, also for negative values */
    int32_t half = averageCount / 2;

    return (averageSum + (averageSum >= 0 ? half : -half)) / averageCount;
}


/* ============================================================
   TEMPERATURE (NTC)
   ============================================================ */

/*
 * Reads the NTC and returns the filtered temperature in hundredths
 * of a degree Celsius, or TEMPERATURE_INVALID on a sensor fault.
 */
static int32_t getTemperature(void)
{
    uint16_t adc = adc_read_average();

    if (adc <= ADC_FAULT_LOW || adc >= ADC_FAULT_HIGH)
    {
        moving_average_reset();   /* do not mix old data after a fault */
        return TEMPERATURE_INVALID;
    }

    /* NTC on top of the divider: R_ntc = R_fixed * (1023 - adc) / adc */
    float resistance = FIXED_RESISTOR_OHM *
                       (float)(ADC_FULL_SCALE - adc) / (float)adc;

    /*
     * Beta equation: 1/T = 1/T25 + ln(R/R25) / Beta   (T in kelvin)
     * https://en.wikipedia.org/wiki/Thermistor#B_or_%CE%B2_parameter_equation
     * logf(): https://en.cppreference.com/w/c/numeric/math/log
     */
    float inverseKelvin = 1.0f / NTC_T25_KELVIN +
                          logf(resistance / NTC_R25_OHM) / NTC_BETA_K;

    float celsius = 1.0f / inverseKelvin - KELVIN_OFFSET;

    int32_t centi = (int32_t)(celsius * 100.0f +
                              (celsius >= 0.0f ? 0.5f : -0.5f));

    return moving_average(centi + TEMPERATURE_OFFSET_CENTI);
}


/* ============================================================
   MAIN
   ============================================================ */

int main(void)
{
    /*
    * HCLK = 24 MHz HSI / 6 = 4 MHz. RCC_HCLKConfig() overwrites the prescaler
    * that the SYSCLK_FREQ define in platformio.ini set up (it does not divide
    * "on top of" the 8 MHz mode).
    * Prescaler values (RCC_SYSCLK_Div1 ... Div256):
    * https://github.com/openwch/ch32v003/blob/main/EVT/EXAM/SRC/Peripheral/inc/ch32v00x_rcc.h
    */
    RCC_HCLKConfig(RCC_SYSCLK_Div6);

    SystemCoreClockUpdate();

    tick_init();
    i2c_init();
    adc_init();
    onewire_init();    // Initialize shared physical pin 8 for 1-Wire

    uint8_t  oledReady = 0;

    /* The three 5 s ticks (all in units of the 10 ms SysTick) */
    uint32_t nextNtcRead     = 0;     /* internal temperature (NTC)       */
    uint32_t nextDs18b20     = 0;     /* external temperature (DS18B20)   */
    uint32_t nextScreenSwap  = 0;     /* which screen is on the display   */

    bool     ds18b20Converting = false;
    uint32_t ds18b20ReadyAt    = 0;

    int32_t internalTemperature = TEMPERATURE_INVALID;
    int32_t externalTemperature = TEMPERATURE_INVALID;

    bool showInternal = true;
    bool redraw       = false;

    while (1)
    {
        uint32_t now = systemTicks;

        /* Non-blocking 500 ms OLED power-up wait */
        if (!oledReady)
        {
            if (now >= OLED_POWERUP_TICKS)
            {
                oled_init();
                oledReady = 1;

                nextNtcRead    = now;                       /* first reading right away */
                nextDs18b20    = now + DS18B20_FIRST_TICKS; /* ready before "External"  */
                nextScreenSwap = now + SCREEN_TICKS;        /* starts on "Internal"     */
            }

            continue;
        }

        /* Signed subtraction stays correct when the counter wraps */

        /* Tick 1: internal temperature (NTC) */
        if ((int32_t)(now - nextNtcRead) >= 0)
        {
            nextNtcRead += NTC_TICKS;

            internalTemperature = getTemperature();            

            if (showInternal)
                redraw = true;
        }

        /* Tick 2: external temperature (DS18B20), in two non-blocking steps */
        if (!ds18b20Converting)
        {
            if ((int32_t)(now - nextDs18b20) >= 0)
            {
                nextDs18b20 += DS18B20_TICKS;

                if (ds18b20_start_conversion())
                {
                    ds18b20Converting = true;
                    ds18b20ReadyAt    = now + DS18B20_CONVERSION_TICKS;
                }
                else
                {
                    externalTemperature = TEMPERATURE_INVALID;   /* no sensor answered */

                    if (!showInternal)
                        redraw = true;
                }
            }
        }
        else if ((int32_t)(now - ds18b20ReadyAt) >= 0)
        {
            ds18b20Converting   = false;
            externalTemperature = ds18b20_read_temperature();

            if (!showInternal)
                redraw = true;
        }

        /* Tick 3: swap the screen */
        if ((int32_t)(now - nextScreenSwap) >= 0)
        {
            nextScreenSwap += SCREEN_TICKS;

            showInternal = !showInternal;
            redraw       = true;
        }

        /* One display refresh, however many of the above asked for it */
        if (redraw)
        {
            redraw = false;

            oled_clear();
            oled_draw_screen(showInternal,
                             showInternal ? internalTemperature
                                          : externalTemperature);
            oled_update();
        }
    }
}
