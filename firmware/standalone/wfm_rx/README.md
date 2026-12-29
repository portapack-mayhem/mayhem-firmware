# Standalone WFM Receiver (`wfm_rx`)

Full-featured standalone Wideband FM receiver built as an independent `.ppmp` (Cortex-M0 UI) + `.ppbb` (Cortex-M4 baseband) pair using Standalone API v5 and the Mayhem-compatible standalone SDK wrappers.

- **Default frequency:** `103.3000 MHz`
- **Drop-in Mayhem-compatible API (`firmware/standalone/common/ui/`):**
  - `portapack.hpp` / `audio.hpp` / `baseband_api.hpp` / `receiver_model.hpp` / `transmitter_model.hpp` (`portapack::receiver_model`, `portapack::transmitter_model`, `radio::`, `audio::`, `baseband::run_image(...)`)
  - `ui_receiver.hpp` / `ui_freq_field.hpp` (`RxFrequencyField`, `TxFrequencyField`, `RFAmpField`, `LNAGainField`, `VGAGainField`, `TXGainField`, `AudioVolumeField`, `LevelBar`)
  - `standalone_app_main.hpp` (`standalone::AppView` + `STANDALONE_APP_MAIN(...)` entry-point macro)
  - `standalone_app.cmake` (`add_standalone_app(...)`) + `standalone_baseband.cmake` (`add_standalone_baseband(...)`)
- **Standalone M4 WFM baseband (`wfm_rx.ppbb`):** 3.072 Msps `fs/4` decimation, FM discriminator, 19 kHz pilot PLL + 38 kHz L-R stereo decoder, 48 kHz HPF + de-emphasis, direct I2S audio DMA output. Zero dependency on `message.hpp` or `portapack_shared_memory.hpp`; runs on both HackRF One and HackRF Pro.

## Build (out-of-tree)

```sh
cmake -S firmware/standalone/wfm_rx -B build-wfm-rx -G Ninja \
    -DCMAKE_C_COMPILER=arm-none-eabi-gcc \
    -DCMAKE_CXX_COMPILER=arm-none-eabi-g++ \
    -DCMAKE_OBJCOPY=arm-none-eabi-objcopy
cmake --build build-wfm-rx
```

## Install

Copy both generated files to `/APPS/` on the SD card:
- `/APPS/wfm_rx.ppmp`
- `/APPS/wfm_rx.ppbb`

Launch **Receive → WFM Standalone**.
