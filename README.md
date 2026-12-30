<div align="center">
  <br>
  <h1>SIGIL DWT <br><sup>Images in the spectrogram of your audio</sup></h1>
  <p>
    <a href="https://github.com/manwell47/sigil-dwt/releases/latest"><img src="https://img.shields.io/badge/Download-Latest_Release-00e5ff?style=for-the-badge&logo=download" alt="Download Release"></a>
    <a href="https://github.com/manwell47/sigil-dwt/actions"><img src="https://img.shields.io/github/actions/workflow/status/manwell47/sigil-dwt/build.yml?branch=main&style=for-the-badge&logo=github" alt="Build Status"></a>
    <img src="https://img.shields.io/badge/C%2B%2B-20-blue.svg?style=for-the-badge&logo=c%2B%2B" alt="C++20">
    <img src="https://img.shields.io/badge/JUCE-9.0-4caf50.svg?style=for-the-badge&logo=c%2B%2B" alt="JUCE 9">
    <img src="https://img.shields.io/badge/Platform-Win%20%7C%20Mac%20%7C%20Linux-0078d7.svg?style=for-the-badge" alt="Platforms">
  </p>
  <p>
    <strong>A free, open-source VST3 plugin and standalone application that draws images in the high frequencies of an audio signal. Built with C++ and JUCE.</strong>
  </p>
  <br>
</div>

![Sigil DWT Screenshot](Assets/screenshot.png)

> **SIGIL DWT** draws the contours of an image (photographs, typography, logos) in the spectrum of an audio signal, where any spectrogram (such as the one in **iZotope RX**) can show them.

The image is a bank of quiet sines added on top of the audio, between 15 and 24 kHz with the factory presets. The original signal is never filtered: below that band, what comes out is what went in.

---

## ✨ Features at a Glance

| 🎚️ Audio | 🖼️ Image | ⚡ Performance |
| :--- | :--- | :--- |
| **Additive only**: the dry signal is never filtered, delayed or limited. | **Dual Sobel filter**: contours from the luminance and alpha channels. | **Lock-free audio thread**: no locks, no allocations. |
| **Follows the music**: the watermark rises and falls with the level of its own band. | **PNG and JPG**, with or without transparency. | **SIMD oscillator bank**: 320 sines in about 0.6 % of one core (stereo, 48 kHz, development PC). |
| **32-bit float WAV export** (standalone). | **Honest view**: shows the watermark boosted ×30 or at its real level, and always its real level in dBFS and the headroom. | **Background work**: image analysis, export and detection never block the audio. |

---

## 🚀 How It Works

### 1. From the image to a mask
A **Sobel filter** runs on the luminance and on the alpha channel, and the stronger of the two gradients wins. It works for opaque photographs and for transparent logos. The result is a mask of 320 × 320 contours. There is no neural network.

### 2. From the mask to sound
Every row of the mask is a sine and every column a moment in time. The 320 sines are spread over up to 5 kHz above the chosen frequency. When the sample rate leaves no room for that, the band is narrowed or moved down, and the spectrogram says so.

### 3. Level that follows the music
A band-pass filter (Butterworth, 48 dB per octave on each side), tuned to the band of the image, measures how loud the music is there, and the watermark follows it. In silence it falls to a fixed floor: about −60 dBFS with Stealth, −52 dBFS with Balanced.

### 4. Lock-free hand-over
Masks reach the audio thread through a lock-free **triple buffer** with a single atomic index.

### What it is not
*   **It does not use wavelets.** "DWT" remains in the name for historical reasons: earlier versions measured the level of the music with a Daubechies 4 transform. That code is gone.
*   **It does not hide data.** It is a picture that anyone with a spectrogram can see, and that a low-pass filter removes.

---

## 🔍 Detection (standalone)

The **Verify** tab looks for the current image in an audio file: choose it, or drop it on the window. It needs the same image, frequency, length and blanking as when the file was rendered. It averages every repetition and gives a similarity score: 0.2 or more is a match, and anything below is *inconclusive*, which does not mean that there is no watermark.

Scores measured with one test picture on two whole songs:

| Format | Stealth | Balanced | High definition |
| :--- | :--- | :--- | :--- |
| WAV, 32-bit float | 0.83 / 0.69 | 0.88 / 0.63 | 0.90 / 0.91 |
| FLAC, 44.1 kHz, 16-bit | 0.75 / 0.58 | 0.90 / 0.66 | 0.91 / 0.91 |
| AAC 256 kbps | 0.34 / 0.35 | 0.78 / 0.67 | 0.86 / 0.87 |
| MP3 320 kbps | 0.28 / 0.33 | 0.71 / 0.72 | 0.85 / 0.85 |
| MP3 192 kbps | 0.03 / 0.03 | 0.47 / 0.49 | 0.49 / 0.49 |
| Opus 128 kbps | 0.07 / 0.25 | 0.47 / 0.66 | 0.69 / 0.79 |

The same songs without a watermark never went over 0.11. Your material will give other figures. The score is a measure of similarity, **not legal proof** of authorship.

---

## 🎛️ Presets

*   **🕵️ Stealth:** the quietest, from 19 kHz up, with long pauses. The hardest to hear, and the first to be lost in MP3 or Opus.
*   **⚖️ Balanced:** from 17 kHz up. Easier to read and it survives common lossy formats, but it can be heard as a faint hiss in quiet passages.
*   **💎 High definition:** from 16 kHz up. The clearest picture, with audible hiss.
*   **🧱 Dense fill:** from 15 kHz up, at full intensity and with short cycles. An effect for sound design, clearly audible.

---

## 📥 Installation

Ready-to-use binaries are compiled automatically for **Windows**, **macOS**, and **Ubuntu Linux** upon every update.

1. Head to the **[Releases Page](https://github.com/manwell47/sigil-dwt/releases/tag/continuous)** in this repository.
2. Download the ZIP file for your operating system (`SIGIL_DWT_Windows.zip`, `SIGIL_DWT_macOS.zip`, or `SIGIL_DWT_Linux.zip`).
3. Extract the ZIP **completely** (Windows: right-click → Properties → *Unblock* → Extract All before running anything).
4. **Windows** — copy the whole `DWT Steganography.vst3` **folder** (the one containing `Contents\x86_64-win\`) into:
   - `C:\Program Files\Common Files\VST3`
   
   The resulting path must be `C:\Program Files\Common Files\VST3\DWT Steganography.vst3\Contents\x86_64-win\DWT Steganography.vst3`.
5. **macOS / Linux** — place the `.vst3` bundle in `/Library/Audio/Plug-Ins/VST3` or `~/.vst3` (`/usr/lib/vst3`).
6. Alternatively, launch the standalone executable from the `Standalone` folder included in the ZIP to use it without a DAW.

> **Windows requirements:** Windows 10 or Windows 11, **64-bit**. No Visual C++ Redistributable and no installer are needed. See [`INSTALL_WINDOWS.txt`](INSTALL_WINDOWS.txt) for details and troubleshooting.

---

## 🛠️ Build Instructions

This project uses CMake and requires **Visual Studio 2022** on Windows (or equivalent on macOS).

```bash
# Clone the repository, with JUCE as a submodule
git clone --recursive https://github.com/manwell47/sigil-dwt.git
cd sigil-dwt

# Create build directory
mkdir build
cd build

# Generate and compile
cmake ..
cmake --build . --config Release

# Optional: run the tests
ctest -C Release --output-on-failure
```

The resulting VST3 plugin can be found in `build/SteganographyPlugin_artefacts/Release/VST3/`.

---

## 📄 License & Legal

Copyright (C) 2026 Manu Amigo.

SIGIL DWT, both its source code and the binaries published here, is free software under the **GNU Affero General Public License, version 3 (AGPLv3)**. See [`LICENSE`](LICENSE). It comes with no warranty.

*   **[JUCE 9](https://juce.com/)** (Raw Material Software) is available under the AGPLv3 or a commercial licence. This project uses it under the **AGPLv3**, so whoever distributes a modified version must also offer its source code under the AGPLv3, unless they hold a commercial JUCE licence and permission from the author of SIGIL DWT.
*   JUCE bundles third-party code (VST3 SDK, FLAC, Ogg Vorbis, libpng, jpeglib and others) under its own licences, listed in `JUCE/LICENSE.md`.
*   The fonts **IBM Plex Sans** and **IBM Plex Mono** (IBM Corp.) are embedded in the binaries under the SIL Open Font License 1.1. See [`Assets/fonts/OFL.txt`](Assets/fonts/OFL.txt).
*   The colour maps **Inferno** and **Viridis** (Nathaniel Smith and Stefan van der Walt) are in the public domain (CC0).
*   VST is a registered trademark of Steinberg Media Technologies GmbH.
