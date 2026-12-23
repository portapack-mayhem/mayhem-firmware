# CW Studio

CW Studio adds a local Morse learning app under **Utilities** on PortaPack Mayhem. Copy `cw_studio.ppmp` into `/APPS` on the SD card. Open the app and tap a tool, or turn the encoder and press Select. Tap the tool title beneath the Mayhem status bar to open the tool picker. The D-pad follows the button layout. Press Up past the top control to reach the real Mayhem status bar, Left/Right to choose an icon, and Down to return. The Mayhem back arrow exits to Utilities.

|Tool|Try it|
|---|---|
|Codebook|Browse 43 letters, digits and punctuation marks. `Group` jumps to another set. `Flash` keys the lamp for the selected character.|
|Timing lab|Set character speed to 18 WPM and effective speed to 12 WPM. Raise only the effective speed to 18. Dits stay at 67 ms while the letter gap drops from 463 to 200 ms.|
|Copy drill|Play a visual prompt and choose one of three answers. Replay before answering. Each completed round counts once. Re-enter the tool to start a new session.|
|Fist coach|Hold and release the on-screen key or the physical Select button. Try a dit, a dit-length pause and a dah. After the letter gap, check `Decoded: A`. The bar and timing feedback show the last hold relative to its target.|
|QSO phrases|Select and flash one of eight short exchanges. The selection is shared with the audio export tool.|
|WAV practice|Select `Write WAV`. Wait for `Saved` and the filename. Open it in **Utilities → WAV Viewer → Open** and press Play. Each file is a 600 Hz, 8 kHz, 8-bit mono practice track.|

Character speed ranges from 8 to 30 WPM. Effective speed ranges from 5 WPM to the character speed. Both the visual sequencer and WAV export use PARIS/Farnsworth timing. Visual playback starts with a half-second lead-in. The app calibrates frame timing against the LPC43xx RTC seconds register. A stopped RTC leaves timing at its initial 60 Hz estimate. Hold duration and the bar update while Select stays physically down, independently of menu key repeat. Files use `/CW00.WAV` through `/CW99.WAV`, skipping occupied WAV and temporary names. Cancellation removes the pending file after a successful close. A media, close or rename error can leave a temporary file for recovery. The app uses the v4 standalone interface and runs locally on the display and SD card. [ARRL timing reference](https://www.arrl.org/files/file/Technology/x9004008.pdf)

To count the flashes in **B**, select B in Codebook, tap Flash once and watch the wide bar beneath the printed code. After the lead-in, it lights once for a dash and three times for a dit. At 18 character WPM each dit and each dark gap lasts about 67 ms. To see the individual marks more easily, set **Timing lab → Char -** to 10 WPM. The dash then lasts 360 ms and each dit and gap lasts 120 ms. Effective WPM sets the spacing between letters and words.

## App format

Mayhem loads two kinds of apps from the SD card's `/APPS` directory. Morse Practice and WAV Viewer use the usual external-app layout. Their `.ppma` builds use Mayhem's native views, and the SD menu checks the app's firmware version tag. Pacman and Digital Rain use the standalone `.ppmp` format. Its menu entry declares the standalone API version the app needs. [SD menu loader](https://github.com/portapack-mayhem/mayhem-firmware/blob/47b395d662d9802858c9645e2f2e32ca853d36fa/firmware/application/ui_external_items_menu_loader.cpp#L224-L316) · [Standalone build targets](https://github.com/portapack-mayhem/mayhem-firmware/blob/47b395d662d9802858c9645e2f2e32ca853d36fa/firmware/standalone/CMakeLists.txt)

CW Studio uses the v4 standalone drawing, input and SD callbacks. It draws the lamp and keying bar and handles focus inside its view. Adopting the external layout would involve porting those controls to native widgets, registering the app in the external build and retesting timing, navigation and SD export. [Contributing Guidelines](https://github.com/portapack-mayhem/mayhem-firmware/wiki/Contributing-Guidelines) · [Repository guidelines](https://github.com/portapack-mayhem/mayhem-firmware/blob/47b395d662d9802858c9645e2f2e32ca853d36fa/AGENT.md)

The app keeps its 43 supported Morse characters in `cw.hpp`: A–Z, 0–9 and `. , ? / = + @`. Their patterns come from Mayhem's ITU table. Codebook, flash playback, the straight-key decoder and WAV export use the same app-local table. Spaces in a phrase control the gap between words.

## Development and verification

The normal `standalone_apps` target includes `cw_studio_app`. You can also build just the latter from a Mayhem checkout with CMake, Ninja and the Arm GNU toolchain on PATH.

```sh
cmake -S firmware/standalone/cw_studio -B build-cw -G Ninja -DCMAKE_CXX_COMPILER=arm-none-eabi-g++
cmake --build build-cw --target cw_studio_app
```

The accompanying `test_ppmp.py` runs the relocatable binary on a Cortex-M Thumb emulator, models the v4 drawing, input and SD callbacks, and checks the exported audio independently of the C++ sequencer. Install Python packages `unicorn==2.1.4` and `Pillow`. From the root of a checkout with the patch applied, run the following. Add `--examples <directory>` to generate a contact sheet and WAV clip.

```sh
python firmware/standalone/cw_studio/tests/test_ppmp.py build-cw/cw_studio.ppmp .
```

On a device, check all six tiles with the touchscreen and encoder, enter an A using Select, then generate a short track and play it through WAV Viewer. Include the firmware revision and PortaPack model with physical test results.

To check WAV export during USB access, select `CQ CQ DE HL1ABC` at 18/12 WPM, tap **Write WAV**, and run `ls /` repeatedly in the Mayhem USB shell while the file is being written. After **Saved**, read the file from the card. The expected size is 116,422 bytes and its SHA-256 is `11b9956c77be71bb1e3b9f346eab74a8d94946d4aa39c85990be09dc9709a395`.
