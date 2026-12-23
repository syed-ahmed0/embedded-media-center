/*
 * COE718 MEDIA CENTER - FINAL DEMONSTRATION SOURCE
 *
 * Overview: RTX4 coordinates joystick input, menu navigation, and two games.
 * The gallery displays three RGB565 Iceland photos, the Audio Player streams
 * PC audio through USB and the LPC1768 DAC, and Backrooms draws an endless
 * first-person maze using integer-only raycasting.
 *
 */

/* System and peripheral headers: LPC1768 registers, LCD drawing, C string formatting, and RTX task APIs. */
/* Device header: LPC1768 register structures and peripheral bit definitions. */
#include "LPC17xx.h"
/* Color constants and 320x240 graphical LCD drawing functions. */
#include "GLCD.h"
/* sprintf() is used to format Snake and Pong score strings. */
#include <stdio.h>
/* CMSIS-RTOS interfaces expose RTX thread creation, delays, and tick counts. */
#include "cmsis_os.h"


/* USB Audio Class driver interfaces. Their implementation remains in the existing support modules. */
/* Legacy USB driver basic integer and boolean types. */
#include "type.h"
/* USB stack definitions and standard device state. */
#include "usb.h"
/* USB audio endpoint, packet, and DMA configuration constants. */
#include "usbcfg.h"
/* Low-level USB peripheral initialization and connection routines. */
#include "usbhw.h"
/* Core USB protocol and endpoint service interfaces. */
#include "usbcore.h"
/* USB Audio Class streaming and sample-rate definitions. */
#include "usbaudio.h"

/* Use the LPC1768 memory-mapped ADC and DAC register addresses directly because the installed CMSIS header uses different field names. */
#define MC_ADC_CR  (*(volatile uint32_t *)0x40034000UL)
#define MC_ADC_GDR (*(volatile uint32_t *)0x40034004UL)
#define MC_DAC_CR  (*(volatile uint32_t *)0x4008C000UL)


/* The USB audio class layer updates VolCur when the Windows host changes the speaker volume. */
extern uint16_t VolCur;

/* Global audio state shared with the USB endpoint callbacks and Timer0 DAC interrupt. */
uint8_t Mute = 0;
uint32_t Volume = 0;
#if USB_DMA
uint32_t *InfoBuf = (uint32_t *)(DMA_BUF_ADR);
short *DataBuf = (short *)(DMA_BUF_ADR + 4u * P_C);
#else
uint32_t InfoBuf[P_C];
short DataBuf[B_S];
#endif
uint16_t DataOut = 0;
uint16_t DataIn = 0;
uint8_t DataRun = 0;

/* Gallery images are embedded RGB565 pixel arrays compiled in separate translation units. */

extern const unsigned char iceland_rock[40960];
extern const unsigned char iceland_valley[40960];
extern const unsigned char iceland_falls[40960];

/* Joystick GPIO bit masks: each direction is active-low on the MCB1700 board. */
/* Assign the GPIO bit used by this joystick control. */
#define KBD_SELECT 0x01u
/* Assign the GPIO bit used by this joystick control. */
#define KBD_UP 0x08u
/* Assign the GPIO bit used by this joystick control. */
#define KBD_RIGHT 0x10u
/* Assign the GPIO bit used by this joystick control. */
#define KBD_DOWN 0x20u
/* Assign the GPIO bit used by this joystick control. */
#define KBD_LEFT 0x40u
/* Assign the GPIO bit used by this joystick control. */
#define KBD_MASK 0x79u

/* Menu sizes, image dimensions, and drawing constants are centralized here. */
#define FONT 0
#define MENU_COUNT 4
#define GAME_COUNT 2
#define GALLERY_COUNT 3
#define IMAGE_W 128u
#define IMAGE_H 160u

/* Snake uses a 24-by-16 grid; each logical cell occupies a 10-pixel square. */
/* Set a Snake grid coordinate or dimension in LCD pixels/cells. */
#define GRID_LEFT 40u
/* Set a Snake grid coordinate or dimension in LCD pixels/cells. */
#define GRID_TOP 40u
#define CELL 10u
/* Set a Snake grid coordinate or dimension in LCD pixels/cells. */
#define GRID_W 24u
/* Set a Snake grid coordinate or dimension in LCD pixels/cells. */
#define GRID_H 16u
#define SNAKE_CAPACITY (GRID_W * GRID_H)
#define SNAKE_START_LENGTH 4u
#define SNAKE_TICK_MS 230u


/* Volatile RTX-shared state records held buttons, newly pressed buttons, and game hand-off. */
static volatile unsigned int rtos_held_buttons = 0u;
/* Consume the pending key events so they do not trigger twice. */
static volatile unsigned int rtos_pressed_buttons = 0u;
/* Send Snake or Pong selection to the game thread. */
static volatile unsigned int rtos_game_request = 0u; 
/* Give LCD ownership back to the UI thread. */
static volatile unsigned int rtos_game_busy = 0u;
static volatile unsigned int rtos_input_ready = 0u;
static unsigned int menu_index = 0u;
static unsigned int gallery_index = 0u;
static unsigned int game_index = 0u;
/* A table of pointers lets the gallery select images without copying pixel data. */
static const unsigned char *const gallery_images[GALLERY_COUNT] = {
    iceland_rock, iceland_valley, iceland_falls
};

/* Configure joystick pins as digital GPIO inputs on port 1. */
static void joystick_init(void) {
/* Select the desired pin function in the LPC1768 pin multiplexer. */
LPC_PINCON->PINSEL3 &= ~((3u << 8) | (3u << 14) | (3u << 16) |
(3u << 18) | (3u << 20));
/* Clear these bits to configure joystick pins as inputs. */
LPC_GPIO1->FIODIR &= ~(KBD_MASK << 20);
}

/* Read the five-way joystick and invert its active-low GPIO levels. */
static unsigned int get_button(void) {
/* Shift joystick bits into position and invert the active-low readings. */
return (~(LPC_GPIO1->FIOPIN >> 20)) & KBD_MASK;
}


/* Yield for 10 RTX ticks so other threads can execute between input checks. */
static void small_delay(unsigned int unused) {
(void)unused;
osDelay(10u);
}

/* Atomically consume button press edges so an event is handled only once. */
static unsigned int button_press(void) {
unsigned int key;
/* Briefly prevent interrupt-driven interference during the shared-state update. */
__disable_irq();
/* Copy all pending key presses before clearing the shared latch. */
key = rtos_pressed_buttons;
/* Consume the pending key events so they do not trigger twice. */
rtos_pressed_buttons = 0u;
/* Re-enable interrupts immediately after the small critical section. */
__enable_irq();
return key;
}

/* Read the continuously held joystick state, useful for smooth paddle movement. */
static unsigned int held_button(void) {
return rtos_held_buttons;
}

/* The high-priority input thread runs for the entire lifetime of the application. */
static void input_thread(void const *argument) {
unsigned int previous = 0u, current, edges;
(void)argument;
joystick_init();
for (;;) {
/* Sample which joystick buttons are currently held. */
current = get_button();
/* Retain only newly pressed buttons that were not held on the previous scan. */
edges = current & ~previous;
/* Briefly prevent interrupt-driven interference during the shared-state update. */
__disable_irq();
/* Latch new press events until a consumer reads them. */
rtos_pressed_buttons |= edges;
/* Publish the current held-button mask to gameplay loops. */
rtos_held_buttons = current;
/* Re-enable interrupts immediately after the small critical section. */
__enable_irq();
/* Remember this scan for edge detection on the next iteration. */
previous = current;
/* Let the UI thread know initial joystick setup has completed. */
rtos_input_ready = 1u;
osDelay(10u);
}
}

/* Write one LCD text row with a black background and a caller-selected foreground color. */
static void lcd_line(unsigned int line, unsigned int color, char *s) {
/* Set the background color used by LCD text drawing. */
GLCD_SetBackColor(Black);
/* Set the foreground color for subsequent LCD text or rectangles. */
GLCD_SetTextColor((unsigned short)color);
/* Print text at the chosen LCD character row/column. */
GLCD_DisplayString(line, 0, FONT, (unsigned char *)s);
}

/* Render a consistent Media Center heading and the current screen title. */
static void title(char *s) {
/* Clear the old screen before drawing the selected view. */
GLCD_Clear(Black);
lcd_line(0, Cyan, " COE718 MEDIA CENTER");
lcd_line(2, Yellow, s);
}

/* Draw all four main-menu choices, highlighting the current selection. */
static void menu_draw(void) {
title("Choose an option:");
/* Highlight the selected menu entry and show a cursor marker. */
lcd_line(5, menu_index == 0u ? Green : White,
/* Highlight the selected menu entry and show a cursor marker. */
menu_index == 0u ? " > Photo Gallery" : " Photo Gallery");
/* Highlight the selected menu entry and show a cursor marker. */
lcd_line(7, menu_index == 1u ? Green : White,
/* Highlight the selected menu entry and show a cursor marker. */
menu_index == 1u ? " > Audio Player" : " Audio Player");
/* Highlight the selected menu entry and show a cursor marker. */
lcd_line(9, menu_index == 2u ? Green : White,
/* Highlight the selected menu entry and show a cursor marker. */
menu_index == 2u ? " > Game Center" : " Game Center");
/* Highlight the selected menu entry and show a cursor marker. */
lcd_line(11, menu_index == 3u ? Green : White,
/* Highlight the selected menu entry and show a cursor marker. */
menu_index == 3u ? " > The Backrooms" : " The Backrooms");
lcd_line(14, LightGrey, "UP/DOWN; SEL to open");
}


/* Draw the Game Center submenu containing Snake and Pong. */
static void game_menu_draw(void) {
title("Game Center");
/* Highlight the chosen game and display its selection arrow. */
lcd_line(5, game_index == 0u ? Green : White,
/* Highlight the chosen game and display its selection arrow. */
game_index == 0u ? " > Snake" : " Snake");
/* Highlight the chosen game and display its selection arrow. */
lcd_line(7, game_index == 1u ? Green : White,
/* Highlight the chosen game and display its selection arrow. */
game_index == 1u ? " > Pong" : " Pong");
lcd_line(11, LightGrey, "UP/DOWN: choose");
lcd_line(13, LightGrey, "SEL: play LEFT: back");
}

/* Choose an Iceland photograph and draw it with an identifying label. */
static void gallery_draw(void) {
const unsigned char *picture = gallery_images[gallery_index];
title("Iceland Photo Gallery");
/* Select the label that matches the active Iceland photograph. */
if (gallery_index == 0u) lcd_line(5, White, "1/3 - Volcanic Rock");
/* Select the label that matches the active Iceland photograph. */
else if (gallery_index == 1u) lcd_line(5, White, "2/3 - Waterfall Valley");
else lcd_line(5, White, "3/3 - Waterfall Mist");
/* Transfer the selected RGB565 image data to the LCD at its display coordinates. */
GLCD_Bitmap(96u, 56u, IMAGE_W, IMAGE_H, (unsigned char *)picture);
lcd_line(28, LightGrey, "L/R: browse SEL: exit");
}

/* Keep the Photo Gallery interactive until SELECT returns to the menu. */
static void gallery_run(void) {
unsigned int key;
gallery_draw();
for (;;) {
key = button_press();
if (key & KBD_SELECT) return;
if (key & KBD_RIGHT) {
/* Move forward one picture and wrap to the first after the last. */
gallery_index = (gallery_index + 1u) % GALLERY_COUNT;
gallery_draw();
} else if (key & KBD_LEFT) {
/* Move backward one picture and wrap to the last if needed. */
gallery_index = (gallery_index + GALLERY_COUNT - 1u) % GALLERY_COUNT;
gallery_draw();
}
small_delay(15000u);
}
}

/* Audio-player variables communicate the potentiometer reading and exit request between interrupt and UI contexts. */
/* Extract potentiometer bits from the ADC result to form the volume scaling factor. */
static volatile uint16_t audio_pot_value = 0u;
/* Reset the audio-interrupt counter. */
static volatile uint32_t audio_tick = 0u;
static volatile unsigned int audio_doom_active = 0u;

static volatile unsigned int audio_select_armed = 0u;
static volatile unsigned int audio_exit_requested = 0u;
/* Clear the continuous button-hold counter. */
static volatile unsigned int audio_select_ms = 0u;


/* Start an ADC conversion and sample the physical volume potentiometer. */
static void audio_read_pot(void) {
    uint32_t value;
    uint32_t timeout;

/* Set the START bit to trigger a fresh ADC conversion. */
    MC_ADC_CR |= 0x01000000u; 
/* Limit the ADC polling loop so it cannot wait forever for conversion completion. */
    timeout = 10000u;
    do {
/* Read the ADC global data register, including its completion flag. */
        value = MC_ADC_GDR;
/* Check the ADC DONE bit to determine whether a valid conversion is available. */
        if (value & 0x80000000u) break;
    } while (--timeout != 0u);
/* Clear the ADC START bit after the conversion attempt. */
    MC_ADC_CR &= ~0x01000000u;
/* Check the ADC DONE bit to determine whether a valid conversion is available. */
    if (value & 0x80000000u) {
/* Extract potentiometer bits from the ADC result to form the volume scaling factor. */
        audio_pot_value = (uint16_t)(((value >> 8) & 0xF8u) +
                                     ((value >> 7) & 0x08u));
    }
}

/* Timer0 interrupt: send one audio sample to the DAC at the configured sample rate. */
void TIMER0_IRQHandler(void) {
    long sample;
    uint32_t count;

    if (DataRun) {
/* Read the next 16-bit PCM sample from the USB audio ring buffer. */
        sample = DataBuf[DataOut];
/* Determine how much buffered audio is available, with circular wrap-around. */
        count = (DataIn - DataOut) & (B_S - 1u);
/* Advance the buffer read pointer to keep playback synchronized with USB arrival. */
        if (count == (B_S - P_C * P_S)) DataOut++;
/* Advance the buffer read pointer to keep playback synchronized with USB arrival. */
        if (count > (P_C * P_S)) DataOut++;
/* Wrap the audio read index to the circular buffer capacity. */
        DataOut &= (B_S - 1u);
/* Apply the current volume scaling to the signed audio sample. */
        sample *= (long)Volume;
/* Shift the scaled result back to the output sample range. */
        sample >>= 16;
/* Offset signed PCM into the unsigned DAC midpoint-centered range. */
        sample += 0x8000;
/* Keep the lower sixteen bits used in the DAC conversion. */
        sample &= 0xFFFF;
    } else {
/* Output the midpoint value, representing silence on the DAC. */
        sample = 0x8000;
    }
/* Output the midpoint value, representing silence on the DAC. */
    if (Mute) sample = 0x8000;
/* Write the aligned audio sample to the DAC hardware register. */
    MC_DAC_CR = (uint32_t)sample & 0xFFC0u;

    


    if (!audio_doom_active && (audio_tick & 31u) == 0u) {
        unsigned int keys = get_button();
        if (!(keys & (KBD_SELECT | KBD_LEFT))) {
/* Arm exit detection only after a release, avoiding the opening SELECT press. */
            audio_select_armed = 1u;
/* Clear the continuous button-hold counter. */
            audio_select_ms = 0u;
        } else if (audio_select_armed && !audio_exit_requested) {
            if (++audio_select_ms >= 25u) {
/* Signal that playback should stop and the menu should be restored. */
                audio_exit_requested = 1u;
/* Stop Timer0 so the audio ISR no longer runs. */
                LPC_TIM0->TCR = 0u; 
/* Block new USB interrupts while the Audio Player disconnects. */
                NVIC_DisableIRQ(USB_IRQn);
            }
        }
    }
/* Periodically sample the volume control instead of sampling on every audio interrupt. */
    if ((audio_tick++ & 0x03FFu) == 0u) {
        audio_read_pot();
/* Interpret the USB host mute/zero-volume code as silence. */
        if (VolCur == 0x8000u) Volume = 0u;
/* Combine the host volume with the physical potentiometer setting. */
        else Volume = (uint32_t)VolCur * audio_pot_value;
    }
/* Acknowledge the Timer0 match interrupt in hardware. */
    LPC_TIM0->IR = 1u; 
}

/* Initialize analog pins, audio stream state, and the Timer0 sample clock. */
static void audio_hw_start(void) {
    uint32_t divider, select, pclk;

    NVIC_DisableIRQ(TIMER0_IRQn);
/* Power on the peripheral needed by the current operation. */
    LPC_SC->PCONP |= (1u << 12); 
/* Power on the peripheral needed by the current operation. */
    LPC_SC->PCONP |= (1u << 1);  

    
/* Select the desired pin function in the LPC1768 pin multiplexer. */
    LPC_PINCON->PINSEL1 &= ~((3u << 18) | (3u << 20));
/* Select the desired pin function in the LPC1768 pin multiplexer. */
    LPC_PINCON->PINSEL1 |=  ((1u << 18) | (2u << 20));
/* Configure channel AD0.2 and its conversion settings. */
    MC_ADC_CR = 0x00200E04u; 
/* Set DAC output to its midpoint so silence is emitted initially. */
    MC_DAC_CR = 0x00008000u; 

    
    Mute = 0u;
    Volume = 0u;
/* Reset the USB audio buffer write position. */
    DataIn = 0u;
/* Reset the USB audio buffer read position. */
    DataOut = 0u;
/* Mark USB audio streaming as stopped. */
    DataRun = 0u;
/* Reset the audio-interrupt counter. */
    audio_tick = 0u;
    audio_doom_active = 0u;
    audio_select_armed = 0u;
    audio_exit_requested = 0u;
/* Clear the continuous button-hold counter. */
    audio_select_ms = 0u;
    audio_read_pot();
/* Interpret the USB host mute/zero-volume code as silence. */
    if (VolCur == 0x8000u) Volume = 0u;
/* Combine the host volume with the physical potentiometer setting. */
    else Volume = (uint32_t)VolCur * audio_pot_value;

    
/* Read the Timer0 peripheral-clock divider selection. */
    select = (LPC_SC->PCLKSEL0 >> 2) & 3u;
    divider = (select == 1u) ? 1u :
              ((select == 2u) ? 2u : ((select == 3u) ? 8u : 4u));
/* Compute the current peripheral clock frequency. */
    pclk = SystemCoreClock / divider;
/* Reset Timer0 counter and prescaler. */
    LPC_TIM0->TCR = 2u; 
/* Use Timer0 in regular timer mode rather than counter mode. */
    LPC_TIM0->CTCR = 0u;
/* Count directly from the peripheral clock without prescaling. */
    LPC_TIM0->PR = 0u;
/* Calculate the match interval for the USB audio sample frequency. */
    LPC_TIM0->MR0 = (pclk / DATA_FREQ) - 1u;
/* Request an interrupt and reset the counter upon each match. */
    LPC_TIM0->MCR = 3u; 
    LPC_TIM0->IR = 0xFFu;
/* Discard any previously queued interrupt before starting or exiting. */
    NVIC_ClearPendingIRQ(TIMER0_IRQn);
/* Allow Timer0 interrupts to drive the DAC sample playback. */
    NVIC_EnableIRQ(TIMER0_IRQn);
/* Start Timer0 counting. */
    LPC_TIM0->TCR = 1u;
}

/* Shut down Timer0 and analog peripherals so the remaining Media Center features run normally. */
static void audio_hw_stop(void) {
    
/* Stop Timer0 so the audio ISR no longer runs. */
    LPC_TIM0->TCR = 0u;
    NVIC_DisableIRQ(TIMER0_IRQn);
/* Discard any previously queued interrupt before starting or exiting. */
    NVIC_ClearPendingIRQ(TIMER0_IRQn);
    LPC_TIM0->IR = 0xFFu;
/* Set DAC output to its midpoint so silence is emitted initially. */
    MC_DAC_CR = 0x00008000u; 
/* Clear the ADC START bit after the conversion attempt. */
    MC_ADC_CR &= ~0x01000000u;
/* Power down the peripheral after it is no longer needed. */
    LPC_SC->PCONP &= ~(1u << 1);
/* Power down the peripheral after it is no longer needed. */
    LPC_SC->PCONP &= ~(1u << 12);
/* Mark USB audio streaming as stopped. */
    DataRun = 0u;
}

/* Backrooms renderer configuration: sixteen 20-pixel strips span the full 320-pixel LCD width. */
/* Configure how many vertical slices the 3D scene draws. */
#define RAY_COUNT 16
/* Configure how many vertical slices the 3D scene draws. */
#define RAY_WIDTH 20
#define VIEW_HEIGHT 240
/* Set the width and height of the repeating room motif. */
#define MAP_SIDE 19
/* Set the fixed-point distance corresponding to one maze tile. */
#define MAZE_UNIT 1024

/* The 19-by-19 motif defines walls (1) and traversable floor cells (0). */
static const unsigned char maze_map[MAP_SIDE][MAP_SIDE] = {
 {0,0,0,1,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0},
 {1,1,0,1,1,1,0,1,0,1,0,1,0,1,1,1,0,1,0},
 {0,0,0,0,0,0,0,1,0,0,0,1,0,1,0,0,0,0,0},
 {0,1,1,1,0,1,1,1,0,1,0,1,0,1,0,1,1,1,0},
 {0,1,0,0,0,0,0,1,0,1,0,0,0,1,0,1,0,0,0},
 {0,1,0,1,1,1,0,1,1,1,1,1,0,1,0,1,0,1,1},
 {0,1,0,0,0,1,0,0,0,0,0,1,0,0,0,1,0,0,0},
 {0,1,1,1,1,1,1,1,0,1,0,1,1,1,1,1,1,1,0},
 {0,0,0,0,0,0,0,1,0,1,0,1,0,0,0,0,0,0,0},
 {1,1,1,1,1,1,0,1,0,0,0,1,0,1,0,1,0,1,0},
 {0,0,0,1,0,0,0,0,0,1,0,0,0,1,0,0,0,1,0},
 {0,1,1,1,0,1,1,1,0,1,1,1,1,1,1,1,0,1,1},
 {0,0,0,0,0,1,0,0,0,1,0,0,0,0,0,1,0,0,0},
 {0,1,1,1,1,1,0,1,1,1,0,1,0,0,0,1,1,1,0},
 {0,0,0,1,0,0,0,0,0,0,0,1,0,0,0,1,0,0,0},
 {1,1,0,1,0,1,1,1,1,1,1,1,1,1,1,1,0,1,0},
 {0,1,0,1,0,1,0,0,0,0,0,1,0,0,0,0,0,1,0},
 {0,1,0,1,1,1,0,1,1,0,0,1,0,1,1,1,1,1,0},
 {0,0,0,0,0,0,0,1,0,0,0,0,0,1,0,0,0,0,0}
};

/* Implement mathematical floor division so negative coordinates map to the correct repeating chunk. */
static int maze_div(int n, int d) {
    if (n >= 0) return n / d;
    return -1 - ((-1 - n) / d);
}
/* Return a positive remainder for both positive and negative world coordinates. */
static int maze_mod(int n, int d) {
    int r = n % d;
    return r < 0 ? r + d : r;
}
/* Look up a maze tile without allocating a finite world-sized map. */
static unsigned int maze_wall_cell(int x, int y) {
    int lx, ly, chunkx, chunky;
    unsigned int seed;
/* Convert absolute tile coordinates to a position within the 19-cell motif. */
    lx = maze_mod(x, MAP_SIDE);
/* Convert absolute tile coordinates to a position within the 19-cell motif. */
    ly = maze_mod(y, MAP_SIDE);
    

/* Keep the central cross-corridors open across adjacent map sections. */
    if (lx == 8 || ly == 8) return 0u;
/* Preserve the bordering motif cells to keep corridor geometry stable. */
    if (lx == 7 || lx == 9 || ly == 7 || ly == 9)
/* Return whether the local motif cell is occupied by a wall. */
        return maze_map[ly][lx] != 0u;
/* Identify the repeated map section containing this world position. */
    chunkx = maze_div(x, MAP_SIDE);
/* Identify the repeated map section containing this world position. */
    chunky = maze_div(y, MAP_SIDE);
/* Derive deterministic variation from chunk and tile coordinates. */
    seed = ((unsigned int)chunkx * 1103515245u) ^
           ((unsigned int)chunky * 2654435761u) ^
           ((unsigned int)lx * 97u) ^ ((unsigned int)ly * 193u);
    


/* Occasionally open a wall tile to produce variation without blocking corridors. */
    if ((seed & 31u) == 3u) return 0u;
/* Return whether the local motif cell is occupied by a wall. */
    return maze_map[ly][lx] != 0u;
}


/* Precomputed cosine values use a 1024-based fixed-point scale; 64 entries represent a full rotation. */
static const short maze_cos[64] = {
     1024,  1019,  1004,   980,   946,   903,   851,   792,
      724,   650,   569,   483,   392,   297,   200,   100,
        0,  -100,  -200,  -297,  -392,  -483,  -569,  -650,
     -724,  -792,  -851,  -903,  -946,  -980, -1004, -1019,
    -1024, -1019, -1004,  -980,  -946,  -903,  -851,  -792,
     -724,  -650,  -569,  -483,  -392,  -297,  -200,  -100,
        0,   100,   200,   297,   392,   483,   569,   650,
      724,   792,   851,   903,   946,   980,  1004,  1019
};
/* Precomputed sine values eliminate trigonometry during every rendered frame. */
static const short maze_sin[64] = {
        0,   100,   200,   297,   392,   483,   569,   650,
      724,   792,   851,   903,   946,   980,  1004,  1019,
     1024,  1019,  1004,   980,   946,   903,   851,   792,
      724,   650,   569,   483,   392,   297,   200,   100,
        0,  -100,  -200,  -297,  -392,  -483,  -569,  -650,
     -724,  -792,  -851,  -903,  -946,  -980, -1004, -1019,
    -1024, -1019, -1004,  -980,  -946,  -903,  -851,  -792,
     -724,  -650,  -569,  -483,  -392,  -297,  -200,  -100
};
/* Store the player position in fixed-point coordinates and heading as a 0-to-63 angle index. */
static int maze_px = 8704, maze_py = 6656;
static unsigned int maze_dir = 0u;

/* Check collision using the same virtual wall map as the raycaster. */
static unsigned int maze_is_wall(int x, int y) {
/* Convert fixed-point world coordinates into tile coordinates before testing the map. */
    return maze_wall_cell(maze_div(x, MAZE_UNIT), maze_div(y, MAZE_UNIT));
}

/* Draw a filled LCD rectangle, avoiding work for zero-width or zero-height regions. */
static void maze_bar(int x, int y, unsigned int w,
                     unsigned int h, unsigned short color) {
    if (w == 0u || h == 0u) return;
/* Set the foreground color for subsequent LCD text or rectangles. */
    GLCD_SetTextColor(color);
/* Fill a solid rectangular region of the LCD without a framebuffer. */
    GLCD_Bargraph((unsigned int)x, (unsigned int)y, w, h, 1024u);
}

/* Render the first-person scene with one distance-sampled vertical strip per ray. */
static void maze_draw_frame(void) {
    int col, dx, dy, rayx, rayy, camera, mx, my;
    int stepx, stepy, delta_x, delta_y, side_x, side_y;
    int dist, side, hit, i, height, ytop, floor_start;
    int band_y, floor_band;
    unsigned int surface_id;
    unsigned short wall_color, ceiling_color, floor_color;

/* Load the view direction X component from the fixed-point cosine table. */
    dx = (int)maze_cos[maze_dir];
/* Load the view direction Y component from the fixed-point sine table. */
    dy = (int)maze_sin[maze_dir];
/* Cast one ray for each 20-pixel-wide screen strip. */
    for (col = 0; col < RAY_COUNT; ++col) {
/* Map the current strip across the horizontal field of view. */
        camera = ((2 * col + 1 - RAY_COUNT) * 680) / RAY_COUNT;
/* Rotate the camera-plane offset to obtain this ray X direction. */
        rayx = dx - (dy * camera) / 1024;
/* Rotate the camera-plane offset to obtain this ray Y direction. */
        rayy = dy + (dx * camera) / 1024;
/* Find the player's current maze grid column. */
        mx = maze_div(maze_px, MAZE_UNIT);
/* Find the player's current maze grid row. */
        my = maze_div(maze_py, MAZE_UNIT);

        if (rayx < 0) {
/* Walk the ray toward smaller X tile indices. */
            stepx = -1;
/* Calculate distance between successive vertical grid crossings. */
            delta_x = (1024 * 1024) / (-rayx);
/* Initialize distance to the first vertical grid boundary. */
            side_x = ((maze_px - mx * 1024) * 1024) / (-rayx);
        } else if (rayx > 0) {
/* Walk the ray toward larger X tile indices. */
            stepx = 1;
/* Calculate distance between successive vertical grid crossings. */
            delta_x = (1024 * 1024) / rayx;
/* Initialize distance to the first vertical grid boundary. */
            side_x = (((mx + 1) * 1024 - maze_px) * 1024) / rayx;
        } else {
            stepx = 0;
/* Calculate distance between successive vertical grid crossings. */
            delta_x = 0x3FFFFF;
/* Initialize distance to the first vertical grid boundary. */
            side_x = 0x3FFFFF;
        }
        if (rayy < 0) {
/* Walk the ray toward smaller Y tile indices. */
            stepy = -1;
/* Calculate distance between successive horizontal grid crossings. */
            delta_y = (1024 * 1024) / (-rayy);
/* Initialize distance to the first horizontal grid boundary. */
            side_y = ((maze_py - my * 1024) * 1024) / (-rayy);
        } else if (rayy > 0) {
/* Walk the ray toward larger Y tile indices. */
            stepy = 1;
/* Calculate distance between successive horizontal grid crossings. */
            delta_y = (1024 * 1024) / rayy;
/* Initialize distance to the first horizontal grid boundary. */
            side_y = (((my + 1) * 1024 - maze_py) * 1024) / rayy;
        } else {
            stepy = 0;
/* Calculate distance between successive horizontal grid crossings. */
            delta_y = 0x3FFFFF;
/* Initialize distance to the first horizontal grid boundary. */
            side_y = 0x3FFFFF;
        }
/* Initialize the candidate wall distance for this ray. */
        dist = 1024;
/* Record that the ray crossed a vertical grid boundary. */
        side = 0;
/* Mark the ray as not having hit a wall yet. */
        hit = 0;
/* Limit ray traversal to 48 grid steps to bound CPU work. */
        for (i = 0; i < 48; ++i) {
/* Choose the next nearest grid crossing using DDA ray stepping. */
            if (side_x < side_y) {
                dist = side_x;
/* Advance the ray to its following vertical grid crossing. */
                side_x += delta_x;
/* Enter the next maze cell along the X axis. */
                mx += stepx;
/* Record that the ray crossed a vertical grid boundary. */
                side = 0;
            } else {
                dist = side_y;
/* Advance the ray to its following horizontal grid crossing. */
                side_y += delta_y;
/* Enter the next maze cell along the Y axis. */
                my += stepy;
/* Record that the ray crossed a horizontal grid boundary. */
                side = 1;
            }
/* Stop the ray at the first occupied maze cell. */
            if (maze_wall_cell(mx, my)) { hit = 1; break; }
        }
/* Clamp the display distance when no wall is found within the step limit. */
        if (!hit) dist = 16384;
/* Prevent excessively close walls from causing oversized projections. */
        if (dist < 128) dist = 128;
/* Project wall height inversely with distance: farther walls appear shorter. */
        height = (VIEW_HEIGHT * 1024) / dist;
/* Limit the projected wall to the screen height. */
        if (height > VIEW_HEIGHT) height = VIEW_HEIGHT;
        if (height < 1) height = 1;
/* Vertically center each projected wall strip on the display. */
        ytop = (VIEW_HEIGHT - height) / 2;
/* Find the bottom edge of the wall and start of the carpet region. */
        floor_start = ytop + height;

        
/* Apply dark wall colors at greater viewing distances. */
        if (dist > 5200) wall_color = side ? 0x7383u : 0x9BE7u;
/* Choose medium wall colors at intermediate distances. */
        else if (dist > 2800) wall_color = side ? 0x9BC7u : 0xD5CAu;
/* Use brighter wallpaper colors for nearby walls. */
        else wall_color = side ? 0xD5ECu : 0xEED0u;

        
/* Compute a reproducible identifier for the wall's map location. */
        surface_id = ((unsigned int)mx * 31u) ^
                     ((unsigned int)my * 43u);
/* Add occasional stained wallpaper patches on nearby surfaces. */
        if ((surface_id & 7u) == 1u && dist < 4000) {
            wall_color = side ? 0xC50Au : 0xDE0Du;
        }
/* Select one of two aged ceiling shades based on wall location. */
        ceiling_color = ((surface_id & 3u) == 0u) ? 0xBDEEu : 0xB5ACu;
/* Darken the carpet at longer view distances. */
        floor_color = (dist > 3200) ? 0x4264u : 0x5AA5u;

        maze_bar(col * RAY_WIDTH, 0, RAY_WIDTH,
                 (unsigned int)ytop, ceiling_color);
        maze_bar(col * RAY_WIDTH, ytop, RAY_WIDTH,
                 (unsigned int)height, wall_color);
        maze_bar(col * RAY_WIDTH, floor_start, RAY_WIDTH,
                 (unsigned int)(VIEW_HEIGHT - floor_start), floor_color);

        


/* Position a thin wallpaper band near the lower wall edge. */
        band_y = ytop + (height * 3) / 4;
        if (height > 35 && dist < 3800 && band_y < floor_start - 2) {
            maze_bar(col * RAY_WIDTH, band_y, RAY_WIDTH, 2u,
                     side ? 0xA469u : 0xB50Bu);
        }

        
/* Position a subtle carpet seam within the floor region. */
        floor_band = floor_start + (VIEW_HEIGHT - floor_start) / 2;
        if ((col & 1) == 0 && floor_band + 2 < VIEW_HEIGHT) {
            maze_bar(col * RAY_WIDTH, floor_band, RAY_WIDTH,
                     2u, 0x4A65u);
        }
/* Yield briefly after drawing several strips so RTX remains responsive. */
        if ((col & 3) == 3) osDelay(1u);
    }
}

/* Backrooms gameplay loop: move and turn through the endless maze. */
static void maze_run_forever(void) {
    unsigned int keys, last_keys, last_draw, now;
    unsigned int select_started = 0u;
    unsigned int select_held = 0u;
    int dx, dy, mx, my, move;
    maze_px = 8704;
    maze_py = 6656;
    maze_dir = 0u;

    
/* Clear the old screen before drawing the selected view. */
    GLCD_Clear(0xB5ACu);
/* Wait until the menu-launch SELECT press is released. */
    while (get_button() & KBD_SELECT) osDelay(10u);
/* Render the current view from the updated player position. */
    maze_draw_frame();
    last_keys = 0u;
/* Timestamp the completed frame to limit redraw frequency. */
    last_draw = osKernelSysTick();

    for (;;) {
        keys = get_button();
/* Read the RTX tick count for frame timing and long-press detection. */
        now = osKernelSysTick();

        

        if (keys & KBD_SELECT) {
            if (!select_held) {
                select_held = 1u;
/* Record the tick when the SELECT hold began. */
                select_started = now;
            } else if ((uint32_t)(now - select_started) >= 400u) {
                

/* Wait until the menu-launch SELECT press is released. */
                while (get_button() & KBD_SELECT) osDelay(10u);
/* Discard stale edge events before redrawing a menu. */
                (void)button_press();
                return;
            }
        } else {
            select_held = 0u;
        }
        if ((keys & (KBD_UP | KBD_DOWN | KBD_LEFT | KBD_RIGHT)) &&
            (keys != last_keys || (uint32_t)(now - last_draw) >= 65u)) {
/* Rotate two of the 64 discrete heading steps counterclockwise. */
            if (keys & KBD_LEFT) maze_dir = (maze_dir + 62u) & 63u;
/* Rotate two of the 64 discrete heading steps clockwise. */
            if (keys & KBD_RIGHT) maze_dir = (maze_dir + 2u) & 63u;
/* Load the view direction X component from the fixed-point cosine table. */
            dx = (int)maze_cos[maze_dir];
/* Load the view direction Y component from the fixed-point sine table. */
            dy = (int)maze_sin[maze_dir];
            move = 0;
/* Set the forward step size in fixed-point maze units. */
            if (keys & KBD_UP) move = 290;
/* Set the backward step size in fixed-point maze units. */
            else if (keys & KBD_DOWN) move = -290;
            if (move != 0) {
/* Compute the candidate next X coordinate. */
                mx = maze_px + dx * move / 1024;
/* Compute the candidate next Y coordinate. */
                my = maze_py + dy * move / 1024;
/* Reject X movement if either side of the player would touch a wall. */
                if (!maze_is_wall(mx + 120, maze_py) &&
                    !maze_is_wall(mx - 120, maze_py)) maze_px = mx;
/* Reject Y movement if the player would collide with a wall. */
                if (!maze_is_wall(maze_px, my + 120) &&
                    !maze_is_wall(maze_px, my - 120)) maze_py = my;
            }
/* Render the current view from the updated player position. */
            maze_draw_frame();
/* Timestamp the completed frame to limit redraw frequency. */
            last_draw = osKernelSysTick();
        }
        last_keys = keys;
/* Yield between Backrooms input checks instead of busy-waiting. */
        osDelay(8u);
    }
}

/* Run the standalone USB Audio Player and return to the main menu after LEFT or SELECT. */
static void audio_run(void) {
    unsigned int keys;
    unsigned int held_ms = 0u;

    title("USB Audio Player");
    lcd_line(5, White,     "USB speaker mode");
    lcd_line(8, LightGrey,"Choose USB Audio on PC");
    lcd_line(11, Green,   "Ready for playback");
    lcd_line(16, Cyan,    "Turn knob for volume");
    lcd_line(20, Yellow,  "LEFT / SEL: Back");
    lcd_line(22, LightGrey,"USB Audio Only");
    lcd_line(26, LightGrey,"COE718  |  RTX4");

/* Configure the analog peripherals and start the DAC sample timer. */
    audio_hw_start();
/* Initialize the USB device stack and audio endpoints. */
    USB_Init();
/* Connect the board to the host as a USB Audio Class device. */
    USB_Connect(TRUE);

    

/* Continue audio playback until the joystick or interrupt requests an exit. */
    while (!audio_exit_requested) {
        keys = get_button();
        if (!(keys & (KBD_SELECT | KBD_LEFT))) {
/* Arm exit detection only after a release, avoiding the opening SELECT press. */
            audio_select_armed = 1u;
            held_ms = 0u;
        } else if (audio_select_armed) {
/* Accumulate held-button time in 20 ms increments. */
            held_ms += 20u;
/* Require a short sustained press so a brief glitch does not exit audio. */
            if (held_ms >= 60u) {
/* Signal that playback should stop and the menu should be restored. */
                audio_exit_requested = 1u;
                break;
            }
        }
        osDelay(20u);
    }

    
/* Stop Timer0 so the audio ISR no longer runs. */
    LPC_TIM0->TCR = 0u;
    NVIC_DisableIRQ(TIMER0_IRQn);
/* Block new USB interrupts while the Audio Player disconnects. */
    NVIC_DisableIRQ(USB_IRQn);
    lcd_line(20, Yellow, "Disconnecting USB...");
/* Tell the USB stack to disconnect the sound device from Windows. */
    USB_Connect(FALSE);
/* Give the USB disconnection a short interval to complete. */
    osDelay(60u);
/* Discard any previously queued interrupt before starting or exiting. */
    NVIC_ClearPendingIRQ(USB_IRQn);
/* Power down the peripheral after it is no longer needed. */
    LPC_SC->PCONP &= ~(1UL << 31);
/* Stop DAC updates and power down the audio-specific peripherals. */
    audio_hw_stop();
}


/* Draw one colored square in the Snake grid using the LCD bargraph primitive. */
static void fill_cell(unsigned int gx, unsigned int gy, unsigned short color) {
/* Set the foreground color for subsequent LCD text or rectangles. */
GLCD_SetTextColor(color);
/* Fill a solid rectangular region of the LCD without a framebuffer. */
GLCD_Bargraph(GRID_LEFT + gx * CELL, GRID_TOP + gy * CELL,
CELL - 1u, CELL - 1u, 1024u);
}

/* Configure Timer2 as a polled millisecond clock for Snake and Pong. */
static void snake_timer_start(void) {
unsigned int sel, divider, pclk;
/* Power on the peripheral needed by the current operation. */
LPC_SC->PCONP |= (1u << 22); 
sel = (LPC_SC->PCLKSEL1 >> 12) & 3u;
divider = (sel == 1u) ? 1u : ((sel == 2u) ? 2u : ((sel == 3u) ? 8u : 4u));
/* Compute the current peripheral clock frequency. */
pclk = SystemCoreClock / divider;
/* Read Timer2's elapsed-millisecond counter. */
LPC_TIM2->TCR = 2u; 
LPC_TIM2->CTCR = 0u; 
/* Prescale Timer2 so its timer counter advances once per millisecond. */
LPC_TIM2->PR = (pclk / 1000u) - 1u;
/* Read Timer2's elapsed-millisecond counter. */
LPC_TIM2->TCR = 1u; 
}

/* Stop Timer2 and release its peripheral clock after leaving a game. */
static void snake_timer_stop(void) {
/* Read Timer2's elapsed-millisecond counter. */
LPC_TIM2->TCR = 0u;
/* Power down the peripheral after it is no longer needed. */
LPC_SC->PCONP &= ~(1u << 22);
}


/* Encode the four Snake directions as integers for direction and reverse-direction checks. */
#define DIR_UP 0u
#define DIR_RIGHT 1u
#define DIR_DOWN 2u
#define DIR_LEFT 3u


/* Store each Snake body segment as an x/y grid coordinate, with index 0 being the head. */
static unsigned char snake_x[SNAKE_CAPACITY];
static unsigned char snake_y[SNAKE_CAPACITY];
static unsigned int snake_length;
static unsigned int snake_direction;
static unsigned int snake_food_x, snake_food_y;
static unsigned int snake_score;
static unsigned int snake_rng = 0x6D2B79F5u;

/* Generate pseudo-random values for Snake food positions and Pong serve direction. */
static unsigned int snake_random(void) {
/* Update the compact XOR-shift random number state. */
snake_rng ^= snake_rng << 13;
/* Update the compact XOR-shift random number state. */
snake_rng ^= snake_rng >> 17;
/* Update the compact XOR-shift random number state. */
snake_rng ^= snake_rng << 5;
return snake_rng;
}

/* Check whether a candidate grid cell overlaps an existing Snake segment. */
static unsigned int snake_contains(unsigned int x, unsigned int y,
unsigned int count) {
unsigned int i;
for (i = 0u; i < count; ++i) {
/* Assign this body segment's horizontal grid coordinate. */
if ((unsigned int)snake_x[i] == x && (unsigned int)snake_y[i] == y)
return 1u;
}
return 0u;
}


/* Find an unoccupied cell for food, or report that the board is completely filled. */
static unsigned int snake_new_food(void) {
unsigned int index, start, attempt, x, y;
if (snake_length >= SNAKE_CAPACITY) return 0u;
/* Choose a pseudo-random first food-cell candidate. */
start = snake_random() % SNAKE_CAPACITY;
for (attempt = 0u; attempt < SNAKE_CAPACITY; ++attempt) {
index = (start + attempt) % SNAKE_CAPACITY;
x = index % GRID_W;
y = index / GRID_W;
/* Accept this food cell only if it does not overlap the snake. */
if (!snake_contains(x, y, snake_length)) {
snake_food_x = x;
snake_food_y = y;
fill_cell(x, y, Red);
return 1u;
}
}
return 0u;
}

/* Format and display the current Snake score on the LCD. */
static void snake_show_score(void) {
char score_text[40];
/* Format the integer score as readable LCD text. */
sprintf(score_text, "Score: %u ", snake_score);
lcd_line(26, Yellow, score_text);
}

/* Reset the Snake board, initial body, score, heading, and first food position. */
static void snake_reset(void) {
unsigned int i;
/* Clear the old screen before drawing the selected view. */
GLCD_Clear(Black);
lcd_line(0, Cyan, "COE718 - SNAKE");
lcd_line(2, LightGrey, "Arrows: steer");
lcd_line(28, LightGrey, "SELECT: main menu");
/* Initialize the snake with four body segments. */
snake_length = SNAKE_START_LENGTH;
snake_score = 0u;
/* Begin the game moving to the right. */
snake_direction = DIR_RIGHT;
for (i = 0u; i < snake_length; ++i) {
/* Assign this body segment's horizontal grid coordinate. */
snake_x[i] = (unsigned char)(8u - i);
/* Assign this body segment's vertical grid coordinate. */
snake_y[i] = 7u;
}
for (i = 0u; i < snake_length; ++i) {
fill_cell(snake_x[i], snake_y[i], i == 0u ? Yellow : Green);
}
snake_show_score();
/* Read Timer2's elapsed-millisecond counter. */
snake_rng ^= LPC_TIM2->TC + 0x9E3779B9u;
/* Place the next food square at an unoccupied grid position. */
snake_new_food();
}


/* Advance Snake by one grid cell, handling walls, body collisions, growth, and scoring. */
static unsigned int snake_step(void) {
int nx = (int)snake_x[0];
int ny = (int)snake_y[0];
unsigned int i, grows, check_count, old_tail_x, old_tail_y;
/* Move the proposed head one grid cell upward. */
if (snake_direction == DIR_UP) --ny;
/* Move the proposed head one grid cell to the right. */
else if (snake_direction == DIR_RIGHT) ++nx;
/* Move the proposed head one grid cell downward. */
else if (snake_direction == DIR_DOWN) ++ny;
else --nx;

/* End the current round when the new head would leave the grid. */
if (nx < 0 || ny < 0 || nx >= (int)GRID_W || ny >= (int)GRID_H)
return 0u;

/* Determine whether this move eats the food. */
grows = ((unsigned int)nx == snake_food_x &&
(unsigned int)ny == snake_food_y);

/* Exclude the tail from collision checking if it will move away this tick. */
check_count = snake_length - (grows ? 0u : 1u);
if (snake_contains((unsigned int)nx, (unsigned int)ny, check_count))
return 0u;

/* Remember the tail location so it can be erased after movement. */
old_tail_x = snake_x[snake_length - 1u];
/* Remember the tail location so it can be erased after movement. */
old_tail_y = snake_y[snake_length - 1u];
/* Extend the snake by one segment when it eats food. */
if (grows && snake_length < SNAKE_CAPACITY) ++snake_length;
for (i = snake_length - 1u; i > 0u; --i) {
/* Assign this body segment's horizontal grid coordinate. */
snake_x[i] = snake_x[i - 1u];
/* Assign this body segment's vertical grid coordinate. */
snake_y[i] = snake_y[i - 1u];
}
snake_x[0] = (unsigned char)nx;
snake_y[0] = (unsigned char)ny;
/* Erase the old tail square only when the snake did not grow. */
if (!grows) fill_cell(old_tail_x, old_tail_y, Black);

fill_cell(snake_x[1], snake_y[1], Green);
fill_cell(snake_x[0], snake_y[0], Yellow);

if (grows) {
/* Increase the score after consuming food. */
++snake_score;
snake_show_score();
/* Place the next food square at an unoccupied grid position. */
if (!snake_new_food()) return 2u;
}
return 1u;
}

/* Display the win or loss message and instructions for retrying or leaving. */
static void snake_game_over(unsigned int won) {
if (won) lcd_line(2, Green, "YOU WIN! ");
else lcd_line(2, Red, "GAME OVER! ");
lcd_line(28, White, "UP: retry SEL: exit");
}

/* Run Snake at a fixed update interval while accepting joystick direction changes. */
static void game_run(void) {
unsigned int key, status = 1u, proposed, last_move, now;
snake_timer_start();
snake_reset();
/* Read Timer2's elapsed-millisecond counter. */
last_move = LPC_TIM2->TC;

for (;;) {
key = button_press();
if (key & KBD_SELECT) break;
if (status != 1u) {
if (key & KBD_UP) {
snake_reset();
status = 1u;
/* Read Timer2's elapsed-millisecond counter. */
last_move = LPC_TIM2->TC;
}
small_delay(15000u);
continue;
}

proposed = snake_direction;
if (key & KBD_UP) proposed = DIR_UP;
else if (key & KBD_RIGHT) proposed = DIR_RIGHT;
else if (key & KBD_DOWN) proposed = DIR_DOWN;
else if (key & KBD_LEFT) proposed = DIR_LEFT;
/* Reject an immediate 180-degree turn into the snake's own neck. */
if (((proposed + 2u) % 4u) != snake_direction)
snake_direction = proposed;

/* Read Timer2's elapsed-millisecond counter. */
now = LPC_TIM2->TC;
if ((unsigned int)(now - last_move) >= SNAKE_TICK_MS) {
last_move = now;
/* Advance the snake by exactly one scheduled movement step. */
status = snake_step();
if (status != 1u) snake_game_over(status == 2u);
}
small_delay(15000u);
}
snake_timer_stop();
}

/* Define the Pong court bounds, paddle sizes, frame interval, and winning score. */
/* Define a court size, position, or Pong update rule. */
#define PONG_TOP 43
/* Define a court size, position, or Pong update rule. */
#define PONG_BOTTOM 193
/* Define a court size, position, or Pong update rule. */
#define PONG_LX 24
/* Define a court size, position, or Pong update rule. */
#define PONG_RX 290
/* Define a court size, position, or Pong update rule. */
#define PONG_PADDLE_W 5
/* Define a court size, position, or Pong update rule. */
#define PONG_PADDLE_H 32
/* Define a court size, position, or Pong update rule. */
#define PONG_BALL_SIZE 5
/* Define a court size, position, or Pong update rule. */
#define PONG_TICK_MS 35u
/* Define a court size, position, or Pong update rule. */
#define PONG_WIN_SCORE 5u

/* Pong game state tracks the paddle positions, ball velocity, scores, and game-over flag. */
static int pong_player_y, pong_cpu_y;
static int pong_ball_x, pong_ball_y, pong_dx, pong_dy;
static unsigned int pong_player_score, pong_cpu_score;
static unsigned int pong_finished;

/* Draw or erase a rectangular Pong object using the board LCD driver. */
static void pong_rect(int x, int y, unsigned int w, unsigned int h,
unsigned short color) {
/* Set the foreground color for subsequent LCD text or rectangles. */
GLCD_SetTextColor(color);
/* Fill a solid rectangular region of the LCD without a framebuffer. */
GLCD_Bargraph((unsigned int)x, (unsigned int)y, w, h, 1024u);
}

/* Display the player and CPU scores in the header at the top-right of the LCD. */
static void pong_draw_score(void) {
char msg[24];
sprintf(msg, "YOU %u-%u CPU ", pong_player_score, pong_cpu_score);
/* Set the background color used by LCD text drawing. */
GLCD_SetBackColor(Black);
/* Set the foreground color for subsequent LCD text or rectangles. */
GLCD_SetTextColor(Yellow);

/* Print text at the chosen LCD character row/column. */
GLCD_DisplayString(0, 32, FONT, (unsigned char *)msg);
}

/* Draw the two paddles and ball using a shared color. */
static void pong_draw_objects(unsigned short color) {
pong_rect(PONG_LX, pong_player_y, PONG_PADDLE_W, PONG_PADDLE_H, color);
pong_rect(PONG_RX, pong_cpu_y, PONG_PADDLE_W, PONG_PADDLE_H, color);
pong_rect(pong_ball_x, pong_ball_y, PONG_BALL_SIZE, PONG_BALL_SIZE, color);
}

/* Serve the ball from the middle with a selected horizontal direction and varied vertical velocity. */
static void pong_serve(int direction) {
pong_ball_x = 157;
pong_ball_y = 110;
pong_dx = direction * 3;
pong_dy = (int)((snake_random() % 3u) + 1u);
/* Bounce the ball by reversing vertical velocity. */
if (snake_random() & 1u) pong_dy = -pong_dy;
}

/* Reset Pong positions, scores, serve direction, and initial LCD state. */
static void pong_reset(void) {
/* Clear the old screen before drawing the selected view. */
GLCD_Clear(Black);
lcd_line(0, Cyan, "COE718 PONG");
lcd_line(2, LightGrey, "UP/DOWN move paddle");
lcd_line(26, LightGrey, "SELECT: Game Center");
pong_player_y = 100;
pong_cpu_y = 100;
pong_player_score = 0u;
pong_cpu_score = 0u;
pong_finished = 0u;
pong_serve(-1);
pong_draw_score();
/* Draw the ball and both paddles in their new positions. */
pong_draw_objects(White);
}

/* Update Pong: player input, CPU tracking, wall/paddle collisions, scoring, and victory. */
static void pong_step(void) {
int next_x, next_y, paddle_mid, offset;
unsigned int held;
if (pong_finished) return;
/* Erase the previous ball and paddle rectangles before moving them. */
pong_draw_objects(Black);


held = held_button();
/* Move the player paddle upward by three pixels per update. */
if ((held & KBD_UP) && pong_player_y > PONG_TOP) pong_player_y -= 3;
if ((held & KBD_DOWN) &&
/* Move the player paddle downward by three pixels per update. */
pong_player_y < PONG_BOTTOM - PONG_PADDLE_H) pong_player_y += 3;
if (pong_player_y < PONG_TOP) pong_player_y = PONG_TOP;
if (pong_player_y > PONG_BOTTOM - PONG_PADDLE_H)
pong_player_y = PONG_BOTTOM - PONG_PADDLE_H;

/* Find the current vertical center of the CPU paddle. */
paddle_mid = pong_cpu_y + PONG_PADDLE_H / 2;
/* Move the computer paddle downward toward the ball. */
if (pong_ball_y + PONG_BALL_SIZE / 2 > paddle_mid + 3) pong_cpu_y += 2;
else if (pong_ball_y + PONG_BALL_SIZE / 2 < paddle_mid - 3)
/* Move the computer paddle upward toward the ball. */
pong_cpu_y -= 2;
if (pong_cpu_y < PONG_TOP) pong_cpu_y = PONG_TOP;
if (pong_cpu_y > PONG_BOTTOM - PONG_PADDLE_H)
pong_cpu_y = PONG_BOTTOM - PONG_PADDLE_H;

/* Predict the ball's next horizontal position. */
next_x = pong_ball_x + pong_dx;
/* Predict the ball's next vertical position. */
next_y = pong_ball_y + pong_dy;
if (next_y < PONG_TOP) {
next_y = PONG_TOP + (PONG_TOP - next_y);
/* Bounce the ball by reversing vertical velocity. */
pong_dy = -pong_dy;
} else if (next_y + PONG_BALL_SIZE > PONG_BOTTOM) {
next_y = 2 * (PONG_BOTTOM - PONG_BALL_SIZE) - next_y;
/* Bounce the ball by reversing vertical velocity. */
pong_dy = -pong_dy;
}

if (pong_dx < 0 && next_x <= PONG_LX + PONG_PADDLE_W &&
next_x + PONG_BALL_SIZE >= PONG_LX &&
next_y + PONG_BALL_SIZE >= pong_player_y &&
next_y <= pong_player_y + PONG_PADDLE_H) {
next_x = PONG_LX + PONG_PADDLE_W;
/* Bounce the ball by reversing horizontal velocity. */
pong_dx = -pong_dx;
/* Measure how far the ball contacted the paddle from its center. */
offset = (next_y + PONG_BALL_SIZE / 2) -
(pong_player_y + PONG_PADDLE_H / 2);
/* Use the impact offset to vary the bounce angle. */
pong_dy = offset / 5;
if (pong_dy == 0) pong_dy = (snake_random() & 1u) ? 1 : -1;
}
if (pong_dx > 0 && next_x + PONG_BALL_SIZE >= PONG_RX &&
next_x <= PONG_RX + PONG_PADDLE_W &&
next_y + PONG_BALL_SIZE >= pong_cpu_y &&
next_y <= pong_cpu_y + PONG_PADDLE_H) {
next_x = PONG_RX - PONG_BALL_SIZE;
/* Bounce the ball by reversing horizontal velocity. */
pong_dx = -pong_dx;
/* Measure how far the ball contacted the paddle from its center. */
offset = (next_y + PONG_BALL_SIZE / 2) -
(pong_cpu_y + PONG_PADDLE_H / 2);
/* Use the impact offset to vary the bounce angle. */
pong_dy = offset / 5;
if (pong_dy == 0) pong_dy = (snake_random() & 1u) ? 1 : -1;
}

if (next_x < 5) {
/* Award a point to the CPU because the ball passed the player side. */
++pong_cpu_score;
pong_draw_score();
/* End the round once the CPU reaches the target score. */
if (pong_cpu_score >= PONG_WIN_SCORE) pong_finished = 1u;
else pong_serve(1);
} else if (next_x > 310) {
/* Award a point to the player because the ball passed the CPU side. */
++pong_player_score;
pong_draw_score();
/* End the round once the player reaches the target score. */
if (pong_player_score >= PONG_WIN_SCORE) pong_finished = 1u;
else pong_serve(-1);
} else {
pong_ball_x = next_x;
pong_ball_y = next_y;
}

if (pong_finished) {
lcd_line(2, pong_player_score >= PONG_WIN_SCORE ? Green : Red,
pong_player_score >= PONG_WIN_SCORE ?
"YOU WIN! UP: replay" : "CPU WINS! UP: replay");
return;
}
/* Draw the ball and both paddles in their new positions. */
pong_draw_objects(White);
}

/* Run Pong with Timer2-based frame pacing until SELECT returns to Game Center. */
static void pong_run(void) {
unsigned int key, last_tick, now;
snake_timer_start();
pong_reset();
/* Read Timer2's elapsed-millisecond counter. */
last_tick = LPC_TIM2->TC;
for (;;) {
key = button_press();
if (key & KBD_SELECT) break;
if (pong_finished) {
if (key & KBD_UP) {
pong_reset();
/* Read Timer2's elapsed-millisecond counter. */
last_tick = LPC_TIM2->TC;
}
} else {
/* Read Timer2's elapsed-millisecond counter. */
now = LPC_TIM2->TC;
if ((unsigned int)(now - last_tick) >= PONG_TICK_MS) {
last_tick = now;
pong_step();
}
}
small_delay(15000u);
}
snake_timer_stop();
}

/* Handle the Game Center submenu and request games from the dedicated game thread. */
static void game_center_run(void) {
unsigned int key;
game_menu_draw();
for (;;) {
key = button_press();
if (key & KBD_LEFT) return;
if (key & KBD_UP) {
game_index = (game_index + GAME_COUNT - 1u) % GAME_COUNT;
game_menu_draw();
} else if (key & KBD_DOWN) {
game_index = (game_index + 1u) % GAME_COUNT;
game_menu_draw();
} else if (key & KBD_SELECT) {

/* Reserve the LCD for the game thread while the selected game is running. */
rtos_game_busy = 1u;
/* Highlight the chosen game and display its selection arrow. */
rtos_game_request = (game_index == 0u) ? 1u : 2u;
/* Wait for the game thread to finish before redrawing the submenu. */
while (rtos_game_busy) osDelay(20u);

/* Discard stale edge events before redrawing a menu. */
(void)button_press();
game_menu_draw();
}
small_delay(15000u);
}
}

/* The game thread waits for a request, runs the selected game, then releases LCD ownership. */
static void game_thread(void const *argument) {
unsigned int request;
(void)argument;
for (;;) {
/* Check whether the UI requested a new game. */
request = rtos_game_request;
if (request == 0u) {
osDelay(10u);
continue;
}
/* Send Snake or Pong selection to the game thread. */
rtos_game_request = 0u;
if (request == 1u) game_run();
else if (request == 2u) pong_run();
/* Give LCD ownership back to the UI thread. */
rtos_game_busy = 0u;
osDelay(10u);
}
}

/* The UI thread owns the main menu, gallery, audio screen, and Backrooms mode. */
static void ui_thread(void const *argument) {
unsigned int key;
(void)argument;
/* Initialize the LCD hardware once at UI-thread startup. */
GLCD_Init();
/* Yield briefly after drawing several strips so RTX remains responsive. */
while (!rtos_input_ready) osDelay(1u);
menu_draw();
for (;;) {
key = button_press();
if (key & KBD_UP) {
/* Move the main-menu highlight upward with wrap-around. */
menu_index = (menu_index + MENU_COUNT - 1u) % MENU_COUNT;
menu_draw();
} else if (key & KBD_DOWN) {
/* Move the main-menu highlight downward with wrap-around. */
menu_index = (menu_index + 1u) % MENU_COUNT;
menu_draw();
} else if (key & KBD_SELECT) {
/* Highlight the selected menu entry and show a cursor marker. */
if (menu_index == 0u) gallery_run();
/* Highlight the selected menu entry and show a cursor marker. */
else if (menu_index == 1u) audio_run();
/* Highlight the selected menu entry and show a cursor marker. */
else if (menu_index == 2u) game_center_run();
else maze_run_forever();
/* Discard stale edge events before redrawing a menu. */
(void)button_press();
menu_draw();
}
osDelay(10u);
}
}

/* Register three RTX threads and their assigned scheduling priorities. */
osThreadDef(input_thread, osPriorityAboveNormal, 1, 0);
osThreadDef(ui_thread, osPriorityNormal, 1, 0);
osThreadDef(game_thread, osPriorityNormal, 1, 0);

/* Initialize the microcontroller and RTX, create all threads, then start the RTOS scheduler. */
int main(void) {
SystemInit();
/* Initialize RTX kernel bookkeeping before creating threads. */
osKernelInitialize();
/* Create one application thread and halt if allocation fails. */
if (osThreadCreate(osThread(input_thread), NULL) == NULL) for (;;) {}
/* Create one application thread and halt if allocation fails. */
if (osThreadCreate(osThread(game_thread), NULL) == NULL) for (;;) {}
/* Create one application thread and halt if allocation fails. */
if (osThreadCreate(osThread(ui_thread), NULL) == NULL) for (;;) {}
/* Start the RTX scheduler so its threads can execute. */
osKernelStart();
for (;;) {}
}

