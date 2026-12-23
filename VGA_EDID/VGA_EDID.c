//------------------------------------------------------------------------------------------------
//---- VGA_EDID.c (C) 2026 Dave Gaunt                                                         ----
//------------------------------------------------------------------------------------------------
//---- v1.0 - rp2350 program to display VGA EDID monitor display capabilities                 ----
//------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <string.h>
#include "types.h"
#include "pico/stdlib.h"
#include "hardware/i2c.h"

#include "vga111.h"

enum board_pins
{
	PIN_RED = 0, PIN_GREEN, PIN_BLUE, PIN_DDC_SDA = 6, PIN_DDC_SCL, PIN_HSYNC, PIN_VSYNC
};

#define DDC_I2C_INST    i2c1
#define DDC_I2C_ADDR    0x50

typedef struct
{
    char    m_szManufacturer[4];
    u16     m_uProductCode;
    u8      m_uVersion;
    u8      m_uRevision;
    bool    m_bIsDigital;
    u8      m_uWidth_cm;
    u8      m_uHeight_cm;
    char    m_szMonitorName[14];
    u16     m_uPreferredWidth;
    u16     m_uPreferredHeight;
    u8      m_uPreferredRefreshHz;
    u8      m_uEstablishedTimings[3];
    u8      m_uExtensionCount;
    bool    m_bHasRangeLimits;
    u16     m_uMinVert_Hz;
    u16     m_uMaxVert_Hz;
    u16     m_uMinHoriz_kHz;
    u16     m_uMaxHoriz_kHz;
    u16     m_uMaxPixelClock_MHz;
} edid_info_t;

static const u8 sk_uEDIDHeader[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
static u8 s_uEDIDBuffer[128];

//------------------------------------------------------------------------------------------------
//----                                                                                        ----
//------------------------------------------------------------------------------------------------
void ddc_i2c_init(void)
{
    // DDC2B runs at standard 100 kHz
    i2c_init(DDC_I2C_INST, 100 * 1000);
    gpio_set_function(PIN_DDC_SDA, GPIO_FUNC_I2C);
    gpio_set_function(PIN_DDC_SCL, GPIO_FUNC_I2C);
}

//------------------------------------------------------------------------------------------------
//----                                                                                        ----
//------------------------------------------------------------------------------------------------
bool read_base_edid(u8* pBufferEDID)
{
    u8 uOffset = 0x00;

    if (1 != i2c_write_timeout_us(DDC_I2C_INST, DDC_I2C_ADDR, &uOffset, 1, true, 50000))
        return false; // NACK or timeout (monitor not responding)

    if (128 != i2c_read_timeout_us(DDC_I2C_INST, DDC_I2C_ADDR, pBufferEDID, 128, false, 100000))
        return false; // Incomplete read or bus error

    // Verify the 8-byte EDID magic header
    for (int i = 0; i < 8; ++i)
        if (sk_uEDIDHeader[i] != pBufferEDID[i])
            return false;

    // Verify the 128-byte checksum (sum of all bytes mod 256 must equal 0)
    u8 uChecksum = 0;
    for (u8 i = 0; i < 128; ++i)
        uChecksum += pBufferEDID[i];

    if (0 != uChecksum)
        return false;

    return true;
}

//------------------------------------------------------------------------------------------------
//----                                                                                        ----
//------------------------------------------------------------------------------------------------
void parse_base_edid(const u8* pBufferEDID, edid_info_t* pInfo)
{
    memset(pInfo, 0, sizeof(edid_info_t));

    // Manufacturer ID (Big-endian 16-bit packed into three 5-bit letters)
    uint16_t mfg = (pBufferEDID[0x08] << 8) | pBufferEDID[0x09];
    pInfo->m_szManufacturer[0] = ((mfg >> 10) & 0x1F) + 'A' - 1;
    pInfo->m_szManufacturer[1] = ((mfg >> 5)  & 0x1F) + 'A' - 1;
    pInfo->m_szManufacturer[2] = (mfg & 0x1F) + 'A' - 1;
    pInfo->m_szManufacturer[3] = '\0';

    // Product Code & EDID Version
    pInfo->m_uProductCode = pBufferEDID[0x0A] | (pBufferEDID[0x0B] << 8);
    pInfo->m_uVersion = pBufferEDID[0x12];
    pInfo->m_uRevision = pBufferEDID[0x13];

    // Basic Display Parameters
    pInfo->m_bIsDigital = (pBufferEDID[0x14] & 0x80) != 0;
    pInfo->m_uWidth_cm = pBufferEDID[0x15];
    pInfo->m_uHeight_cm = pBufferEDID[0x16];

    // Established Timings (Classic VESA modes)
    pInfo->m_uEstablishedTimings[0] = pBufferEDID[0x23];
    pInfo->m_uEstablishedTimings[1] = pBufferEDID[0x24];
    pInfo->m_uEstablishedTimings[2] = pBufferEDID[0x25];

    // Parse the four 18-byte Descriptor Blocks (0x36 to 0x7D)
    strcpy(pInfo->m_szMonitorName, "Unknown");

    for (int i = 0; i < 4; ++i)
    {
        const u8* pBlk = &pBufferEDID[0x36 + (i * 18)];

        // Check if this is a Display Descriptor (first two bytes == 0x00)
        if ((0x00 == pBlk[0]) && (0x00 == pBlk[1]))
        {
            if (0xFC == pBlk[3]) // Tag 0xFC = Monitor Name
            {
                int len = 0;
                for (int c = 5; c < 18; c++)
                {
                    if (pBlk[c] == 0x0A || pBlk[c] == 0x00)
                        break; // Stop at newline/null

                        pInfo->m_szMonitorName[len++] = (char)pBlk[c];
                }

                pInfo->m_szMonitorName[len] = '\0';
            }
            else if (0xFD == pBlk[3]) // Tag 0xFD = Monitor Range Limits
            {
                pInfo->m_bHasRangeLimits = true;

                // Byte 4 holds +255 Hz / +255 kHz offset flags (used in EDID 1.4+)
                pInfo->m_uMinVert_Hz = pBlk[5] + ((pBlk[4] & 0x01) ? 255 : 0);
                pInfo->m_uMaxVert_Hz = pBlk[6] + ((pBlk[4] & 0x02) ? 255 : 0);
                pInfo->m_uMinHoriz_kHz = pBlk[7] + ((pBlk[4] & 0x04) ? 255 : 0);
                pInfo->m_uMaxHoriz_kHz = pBlk[8] + ((pBlk[4] & 0x08) ? 255 : 0);
                pInfo->m_uMaxPixelClock_MHz = pBlk[9] * 10; // Stored in 10 MHz units
            }

        } 
        else if (0 == pInfo->m_uPreferredWidth) // Otherwise, it's a Detailed Timing Descriptor (First one is Preferred Timing)
        {
            pInfo->m_uPreferredWidth = pBlk[2] | ((pBlk[4] & 0xF0) << 4);
            pInfo->m_uPreferredHeight = pBlk[5] | ((pBlk[7] & 0xF0) << 4);

            u32 pclk_hz = ((u32)(pBlk[0] | (pBlk[1] << 8))) * 10000;
            u16 h_blank  = pBlk[3] | ((pBlk[4] & 0x0F) << 8);
            u16 v_blank  = pBlk[6] | ((pBlk[7] & 0x0F) << 8);

            u32 total_pixels = (u32)(pInfo->m_uPreferredWidth + h_blank) * (pInfo->m_uPreferredHeight + v_blank);

            if (total_pixels > 0)
            {
                // Round to nearest whole Hz
                pInfo->m_uPreferredRefreshHz = (u8)((pclk_hz + (total_pixels / 2)) / total_pixels);
            }
        }
    }

    pInfo->m_uExtensionCount = pBufferEDID[0x7E];
}

//------------------------------------------------------------------------------------------------
//----                                                                                        ----
//------------------------------------------------------------------------------------------------
void draw_edid_screen(const edid_info_t* pInfo)
{
    char szTempString[80];
    u32 x = 14;
    u32 y = 4;

    vga_DrawString(x + 13, y, "=== MONITOR EDID INFO ===", RGB111_CYAN);

    sprintf(szTempString, "Manufacturer : %s              Model ID : 0x%04X", pInfo->m_szManufacturer, pInfo->m_uProductCode);
    vga_DrawString(x, y+=3, szTempString, RGB111_WHITE);
    sprintf(szTempString, "Monitor Name : %-14s   Input    : %s", pInfo->m_szMonitorName, pInfo->m_bIsDigital ? "Digital" : "Analog");
    vga_DrawString(x, y+=2, szTempString, RGB111_WHITE);
    sprintf(szTempString, "EDID Version : %d.%d              Size     : %d x %d cm", pInfo->m_uVersion, pInfo->m_uRevision, pInfo->m_uWidth_cm, pInfo->m_uHeight_cm);
    vga_DrawString(x, y+=2, szTempString, RGB111_WHITE);

    x -= 3;
    vga_DrawString(x + 12, y+=5, "--- PREFERRED TIMING & LIMITS ---", RGB111_YELLOW);

    sprintf(szTempString, "Preferred : %d x %d @ %d Hz", pInfo->m_uPreferredWidth, pInfo->m_uPreferredHeight, pInfo->m_uPreferredRefreshHz);
    vga_DrawString(x, y+=3, szTempString, RGB111_GREEN);

    if (pInfo->m_bHasRangeLimits)
        sprintf(szTempString, "Limits    : %d-%d Hz (V)  ]  %d-%d kHz (H)  ]  Max %d MHz", pInfo->m_uMinVert_Hz, pInfo->m_uMaxVert_Hz, pInfo->m_uMinHoriz_kHz, pInfo->m_uMaxHoriz_kHz, pInfo->m_uMaxPixelClock_MHz);
    else
        sprintf(szTempString, "Limits    : Not specified in base EDID");

    vga_DrawString(x, y+=2, szTempString, RGB111_WHITE);

    x -= 2;
    vga_DrawString(x + 20, y+=5, "--- SUPPORTED MODES ---", RGB111_YELLOW);

    sprintf(szTempString, "(%c) 640x480 @ 60Hz   (%c) 800x600 @ 60Hz   (%c) 1024x768 @ 60Hz",
            (pInfo->m_uEstablishedTimings[0] & (1 << 5)) ? 'x' : ' ',
            (pInfo->m_uEstablishedTimings[0] & (1 << 0)) ? 'x' : ' ',
            (pInfo->m_uEstablishedTimings[1] & (1 << 3)) ? 'x' : ' ');
    vga_DrawString(x, y+=2, szTempString, RGB111_WHITE);

    sprintf(szTempString, "(%c) 720x400 @ 70Hz   (%c) 640x480 @ 75Hz   (%c) 1280x1024 @ 75Hz",
            (pInfo->m_uEstablishedTimings[0] & (1 << 7)) ? 'x' : ' ',
            (pInfo->m_uEstablishedTimings[0] & (1 << 2)) ? 'x' : ' ',
            (pInfo->m_uEstablishedTimings[1] & (1 << 7)) ? 'x' : ' ');
    vga_DrawString(x, y+=2, szTempString, RGB111_WHITE);

    sprintf(szTempString, "Extension Blocks: %d %s", pInfo->m_uExtensionCount, pInfo->m_uExtensionCount > 0 ? "(E-EDID / CTA-861)" : "(Base Only)");
    vga_DrawString(x, y+=5, szTempString, RGB111_CYAN);
}


//------------------------------------------------------------------------------------------------
//----                                                                                        ----
//------------------------------------------------------------------------------------------------
int main()
{
	stdio_init_all();
	vga_Init(PIN_RED, PIN_HSYNC, PIN_VSYNC);
	vga_FilledRect(0, 0, VGA_RESOLUTION_X, VGA_RESOLUTION_Y, RGB111_GREEN);
	vga_FilledRect(1, 1, VGA_RESOLUTION_X-2, VGA_RESOLUTION_Y-2, RGB111_BLACK);

	ddc_i2c_init();

    if (read_base_edid(s_uEDIDBuffer))
    {
        edid_info_t edidInfo;
        parse_base_edid(s_uEDIDBuffer, &edidInfo);
        draw_edid_screen(&edidInfo);
    }

	while(true)
	{
		sleep_ms(16);
	}
}
