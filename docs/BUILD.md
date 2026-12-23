# Reconstructing the demonstration build

## Recorded environment

The supplied Keil project and archived build log identify:

| Item | Recorded value |
| --- | --- |
| Board | Keil MCB1700 |
| Microcontroller | NXP LPC1768 (Cortex-M3) |
| IDE / compiler | Keil MDK 5.31; Arm Compiler 5.06 update 6 (build 750) |
| Device pack | Keil.LPC1700_DFP 2.6.0 |
| CMSIS Core | 5.4.0 |
| CMSIS RTOS | Keil RTX 4.82.0 (CMSIS-RTOS v1 interface) |
| Target | Target 1 |
| Project | Lab3a_demo.uvprojx |
| Scatter file | DMA.sct |

The reference project's relative paths expect the surrounding original course support project. The `keil/` folder is **not** a complete, standalone project directory.

## Required licensed support files

Use the original, authorized board and course support files, including:

- LCD library: GLCD.h, GLCD_SPI_LPC1700.c, Font_6x8_h.h and Font_16x24_h.h.
- Legacy board resources: LED.c/.h, ARM_Ani_16bpp.c and adcuser.c/.h.
- USB Audio Class / USB kernel: type.h, usb.h, usbaudio.h, usbcfg.h, usbcore.c/.h, usbdesc.c/.h, usbhw.h, usbreg.h, usbuser.c/.h, audio.h, and USB_Legacy/usbhw.c.
- RTE components: compatible startup code, CMSIS headers, device configuration and RTX_Conf_CM.c.

Use the compatible toolchain and runtime components from an authorized installation. Do not add third-party support files to a public repository without reviewing their terms.

## Restoration procedure

1. Create a local working copy of the original authorized Keil project folder. Do not overwrite the only copy of the original project.
2. Copy `src/media_center_v17.c` into the root of that working copy.
3. From this repository's root, regenerate the three exact gallery C arrays:

   ```sh
   python tools/generate_gallery_sources.py --output /path/to/local-keil-project
   ```

   The tool uses Python's standard library, verifies dimensions and SHA-256 values, and preserves the original byte sequence (bottom-up scanlines).
4. If required, copy the reference `keil/Lab3a_demo.uvprojx` and `keil/DMA.sct` into the local project's root. Preserve the original relative paths, install the listed packs and resolve the RTE components with Keil's Pack Installer / Manage Run-Time Environment tools.
5. Open the project, select Target 1, confirm that the only application entry point is media_center_v17.c, and rebuild.
6. Connect the MCB1700 board with a supported debug probe, program the firmware and reset. Select a module with the onboard joystick.

## Evidence and limitations

The original build reported zero errors and one warning in ARM_Ani_16bpp.c (file ended without a newline). Machine code / RO / RW / ZI sizes were 20,608 / 130,496 / 268 / 6,212 bytes.

This checkout intentionally excludes the vendor code, older compiled object files, debug artifacts and executable. The reconstruction steps were documented from the archived project configuration; the firmware was not freshly compiled or flashed during repository preparation. The asset generation tool was validated by regenerating all three arrays and comparing bytes against the original archive.
