# Embedded Media Center

**Real-time multimedia firmware for an ARM Cortex-M3 microcontroller**

**[View the hardware demonstration ↓](#hardware-demonstration)** · [Open the original board photograph](docs/photos/hardware.webp) · [View source code](src/media_center_v17.c)

No installation is needed to view the demonstration photographs. This is a physical hardware project, not a browser simulator.

An embedded systems engineering project originally developed and demonstrated on the Keil MCB1700 board (NXP LPC1768) in Fall 2026. The system combines an interactive LCD menu, image gallery, USB audio playback, two lightweight arcade-style games, and a first-person maze renderer in a single firmware application.

`C` · `CMSIS-RTOS / Keil RTX4` · `ARM Cortex-M3` · `USB Audio` · `GPIO` · `ADC/DAC`

## Hardware demonstration

<p align="center">
  <img src="docs/photos/hardware.webp" width="500" alt="Keil MCB1700 development board running the first-person maze, with the LCD, input controls, and USB cabling visible">
</p>
<p align="center"><em>Actual MCB1700 hardware running the maze renderer during the project demonstration.</em></p>

| Main menu | Photo gallery |
| :---: | :---: |
| <img src="docs/photos/menu.webp" width="320" alt="Main menu running on the embedded LCD"> | <img src="docs/photos/gallery-rock.webp" width="320" alt="Volcanic rock photo displayed in the LCD gallery"> |
| **USB Audio Player** | **Grid game (Snake)** |
| <img src="docs/photos/audio.webp" width="320" alt="USB audio player ready-for-playback screen showing volume controls"> | <img src="docs/photos/snake.webp" width="320" alt="Snake gameplay on the LCD showing body, food and score"> |
| **Paddle game** | **First-person maze** |
| <img src="docs/photos/paddle-game.webp" width="320" alt="Player-versus-CPU paddle game with ball and scoreboard"> | <img src="docs/photos/maze.webp" width="320" alt="Integer raycasting maze scene rendered on the LCD"> |

Additional gallery views: [Waterfall Valley](docs/photos/gallery-valley.webp) · [Waterfall Mist](docs/photos/gallery-mist.webp).

The photographs are original demonstration images, showing the physical board and its LCD; they are not simulated screenshots. The audio photograph documents the on-device playback interface, not an independent measurement of audio fidelity.

## Features

| Module | Implementation |
| --- | --- |
| User interface | Joystick-driven menu on a 320 × 240 LCD |
| Photo gallery | Three original Iceland photographs, stored as 128 × 160 RGB565 pixel arrays |
| Audio player | USB Audio Class playback; circular audio buffer, timer-driven DAC output, and ADC-based potentiometer volume control |
| Snake | Grid-based movement, food placement, growth, scoring and collision detection |
| Paddle game | Player-versus-CPU gameplay, timer-paced ball movement, paddle collisions and scoring |
| First-person maze | Integer-only raycasting, procedural map variation, wall collisions and distance shading |

## System architecture

```mermaid
flowchart TD
    J[Five-way joystick / GPIO] --> I[Input thread — above-normal priority]
    I -->|Held states and press edges| U[UI thread — normal priority]
    I -->|Held states and press edges| G[Game thread — normal priority]
    U -->|Game request / display handoff| G
    G -->|Release display on exit| U
    U --> M[Menu, gallery, audio screen, maze]
    M --> L[Graphical LCD]
    G --> L
    P[PC USB audio] --> B[USB driver / circular PCM buffer]
    B --> T[Timer0 ISR]
    A[Volume potentiometer / ADC] --> T
    T --> D[DAC / audio output]
    Q[Timer2] --> G
```

The input thread polls the joystick and latches edge events. The UI thread owns navigation and the display until handing the LCD to the game thread. The audio interrupt independently transfers buffered samples to the DAC. This separation keeps input, display ownership and time-sensitive audio processing distinct.

## Technical decisions

- **Scheduling:** three RTX threads; a higher-priority input task captures press events while UI and game work run at normal priority.
- **Peripheral programming:** direct register access for GPIO, timers, ADC and DAC, using the board-specific USB and LCD drivers.
- **Rendering:** 16 rays across the 320-pixel screen; each ray draws a 20-pixel strip. Fixed-point/integer arithmetic, lookup tables and a bounded grid traversal avoid a floating-point rendering dependency.
- **Resource management:** draw primitives directly to the LCD; use an audio circular buffer and timer-paced animation rather than allocating a full-screen software framebuffer.
- **Mode transitions:** stop the audio timer and USB interrupts before disconnecting the audio device; return display ownership to the UI when leaving a game.

## Original build evidence

| Metric | Recorded result |
| --- | ---: |
| Build errors | 0 |
| Build warnings | 1 (missing final newline in an existing image asset) |
| Machine code | 20,608 bytes |
| Read-only data | 130,496 bytes |
| Read/write initialized data | 268 bytes |
| Zero-initialized data | 6,212 bytes |

These values come from the archived Keil demonstration build log, not a new build or an estimated benchmark.

## Repository

- [Application source](src/media_center_v17.c) — unchanged v17 demonstration firmware.
- [Gallery assets](assets/) — original pixel data, reduced to raw RGB565 files without changing any pixel bytes.
- [Gallery asset generator](tools/generate_gallery_sources.py) — restores the original C arrays and checks file integrity.
- [Architecture and controls](docs/architecture.md) — detailed data flow, module structure and validation checklist.
- [Build and dependencies](docs/BUILD.md) — original Keil project requirements and reconstruction instructions.
- [Keil configuration](keil/) — reference project and scatter-loading configuration.

## Building

The firmware requires the licensed Keil toolchain, device packs, CMSIS RTX, and board support code from the original course project. This repository is an application-level source snapshot; it **does not** redistribute the restricted vendor drivers, generated binaries, or the complete course starter project. It is not a standalone build without those dependencies.

See [build instructions](docs/BUILD.md) for the exact project setup and asset restoration process.

## Project status

Demonstration build archived; hardware testing is not repeated in this repository. The asset restoration utility has been checked against the uploaded source arrays. No new firmware changes or performance claims are made.

Third-party code and trademarks remain the property of their respective owners. No blanket redistribution license is asserted for the project or its dependencies.
