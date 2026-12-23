# Firmware architecture and module guide

The v17 source is a single application translation unit. These logical modules describe its actual implementation, not separate compiled files.

## RTOS and display ownership

```mermaid
sequenceDiagram
    participant Input as Input task
    participant UI as UI task
    participant Game as Game task
    participant LCD as LCD
    Input->>Input: Sample active-low GPIO
    Input->>UI: Latch a press edge
    UI->>LCD: Render main menu
    UI->>Game: Set request and busy flags
    Game->>LCD: Render game until exit
    Game->>UI: Clear busy flag
    UI->>LCD: Restore game submenu
```

- **Input:** active-low joystick reads, edge detection, held-button masks and a brief interrupt-disabled section to publish or consume presses. It sleeps for 10 RTX ticks between scans.
- **UI:** owns the menu, gallery, audio screen and maze; waits while the game thread owns the display.
- **Games:** waits for a request, runs the selected game and returns ownership to the UI.
- **Audio ISR:** Timer0 drives DAC sample output separately from thread scheduling; no RTOS task is required to output each PCM sample.

## Audio data path

```mermaid
flowchart LR
    Host[USB Audio host] --> EP[USB endpoint / DMA]
    EP --> Ring[Circular PCM buffer]
    Ring --> ISR[Timer0 DAC interrupt]
    Knob[Potentiometer] --> ADC[ADC sample]
    ADC --> ISR
    ISR --> DAC[DAC output]
    DAC --> Speaker[Audio output]
```

The USB support driver feeds the circular buffer. Timer0 consumes samples at the configured audio frequency, applies volume scaling and writes the DAC. ADC polling has a bounded wait; the source periodically samples the volume control. On exit, playback is stopped, interrupts are disabled and USB is disconnected before returning to the menu.

## Integer raycasting

1. Represent the player position in fixed-point map units.
2. Use precomputed direction tables and cast 16 rays across the 320-pixel-wide display.
3. Traverse grid cells until a wall is hit, or the bounded 48-step traversal ends.
4. Project wall height from distance, clamp the projection, and shade each 20-pixel-wide vertical strip.
5. Check the candidate movement against map walls; update the player's location only when movement is valid.

The repeating 19 × 19 base map is varied using chunk coordinates and integer hashing. The maze avoids rendering a full software framebuffer and yields between groups of strips. The implementation is a maze exploration demo, not a recreation of a commercial game.

## Hardware and controls

| Mode | Controls |
| --- | --- |
| Menu | Up/down to highlight; select to open |
| Photo gallery | Left/right to browse; select to return |
| Audio | Select the USB speaker on the host; knob adjusts volume; left/select exits |
| Grid game | Directional inputs steer; select returns |
| Paddle game | Up/down moves the paddle; select returns |
| Maze | Up/down translates; left/right turns; hold select to exit |

## Validation checklist for a future hardware run

- Boot: main menu visible; joystick responds to directional and select presses.
- Gallery: all three images render with expected orientation and navigation wraps.
- Audio: host detects USB audio; play a sample; knob changes volume; exit detaches the device; re-enter and repeat.
- Games: steering and collision behavior, scoring, replay and return to menu.
- Maze: walk, turn, verify collision behavior and long-press exit.
- UI: transition repeatedly between modes to check display ownership and responsiveness.

This is a proposed repeatable hardware-test checklist, not a record of newly executed hardware tests.
