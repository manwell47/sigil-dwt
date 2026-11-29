<div align="center">
  <br>
  <h1>SIGIL DWT <br><sup>Audio Steganography</sup></h1>
  <p>
    <a href="https://github.com/manwell47/sigil-dwt/releases/latest"><img src="https://img.shields.io/badge/Download-Latest_Release-00e5ff?style=for-the-badge&logo=download" alt="Download Release"></a>
    <a href="https://github.com/manwell47/sigil-dwt/actions"><img src="https://img.shields.io/github/actions/workflow/status/manwell47/sigil-dwt/build.yml?branch=main&style=for-the-badge&logo=github" alt="Build Status"></a>
    <img src="https://img.shields.io/badge/C%2B%2B-20-blue.svg?style=for-the-badge&logo=c%2B%2B" alt="C++20">
    <img src="https://img.shields.io/badge/JUCE-9.0-4caf50.svg?style=for-the-badge&logo=c%2B%2B" alt="JUCE 9">
    <img src="https://img.shields.io/badge/Platform-Win%20%7C%20Mac%20%7C%20Linux-0078d7.svg?style=for-the-badge" alt="Platforms">
  </p>
  <p>
    <strong>A high-end, cross-platform commercial-grade audio steganography VST3/Standalone plugin built with C++ and JUCE.</strong>
  </p>
  <br>
</div>

![Sigil DWT Screenshot](Assets/screenshot.png)

> **SIGIL DWT** allows you to inject visual data (images, typography, logos) directly into the spectral domain of an audio signal, making them visible in any downstream spectrum analyzer (such as **FabFilter Pro-Q3** or **iZotope RX**).

Designed with a strict mastering philosophy, SIGIL DWT operates within the safe high-frequency band (16 kHz - 22 kHz), prioritizing acoustic transparency over brute-force visual injection, thus preventing phase issues and low-end mud in your mixes.

---

## ✨ Features at a Glance

| 🎚️ Audio Engineering | 🖼️ Computer Vision | ⚡ Performance |
| :--- | :--- | :--- |
| **32-Bit Float Export**: Mathematically lossless WAV export. | **Dual Sobel C++ Filter**: Extracts topological contours from Alpha & Luminance channels. | **Lock-Free Concurrency**: Rock solid audio thread without glitching. |
| **Db4 Wavelets**: Daubechies 4 DWT for zero pre-ringing transients. | **ONNX / U2-Net**: Embedded AI salient object detection. | **Direct2D Acceleration**: 60fps Spectrogram rendering via GPU. |
| **Phase Coherence**: Zero phase-shift below 16 kHz. | **Transparency Safe**: Accurately renders PNG logos and text outlines. | **Background Worker**: Neural net inference running entirely off the audio thread. |

---

## 🚀 Key Technologies

### 1. Dual Sobel Filter (Luminance + Alpha)
Unlike naive image converters, SIGIL DWT uses a custom high-precision **Dual Sobel C++ Filter** that operates simultaneously on the Luminance channel and the Alpha channel. This ensures perfect topological extraction of both opaque photographs (JPEGs) and transparent typography/logos (PNGs) without flattening backgrounds or destroying delicate line work.

### 2. Discrete Wavelet Transform (Daubechies 4)
Instead of using standard FFT/IFFT overlap-add methods that can introduce smearing and pre-ringing artifacts, the audio engine utilizes **Daubechies 4 (Db4) Discrete Wavelet Transforms (DWT)**. This allows for precise subband isolation and modulation, enabling surgically clean frequency injection with ultra-fast transient response.

### 3. Neural Network Integration (ONNX Runtime / U2-Net)
The plugin comes with a fully embedded [ONNX Runtime](https://onnxruntime.ai/) environment, evaluating the **U2-Net** salient object detection neural network in a background thread. While currently bypassed for raw topological accuracy via the Sobel filter, the architecture is primed for hybrid AI-driven silhouette masking.

### 4. Lock-Free Concurrency & Direct2D Safe Rendering
To handle heavy real-time ML inference and 60fps Spectrogram rendering without glitching the audio thread, the architecture features a robust lock-free atomic bridge (single-producer/single-consumer double buffering) and deep image cloning (`createCopy()`) to prevent GPU-level deadlocks in Direct2D.

---

## 🎛️ Mastering-Grade Presets

The plugin offers a specialized preset architecture tailored for professional audio engineers:

*   **🕵️ Stealth Watermark:** Ultra-low intensity and long pacing at 19kHz. Zero added hiss, creating a faint but legally provable watermark for copyright protection.
*   **⚖️ Balanced Print:** The sweet spot at 17kHz. Legible typography acting psychoacoustically as analog high-end "air" or dither.
*   **💎 High Definition:** Maximizes visual aesthetics at 16kHz for promotional easter-eggs, at the cost of perceptible high-end hiss.
*   **🧱 Dense Fill:** Maximum density and rapid pacing for creative sound design transitions over noise synthesizers.

---

## 📥 Installation

Ready-to-use binaries are compiled automatically for **Windows**, **macOS**, and **Ubuntu Linux** upon every update.

1. Head to the **[Releases Page](https://github.com/manwell47/sigil-dwt/releases/tag/continuous)** in this repository.
2. Download the ZIP file for your operating system (`SIGIL_DWT_Windows.zip`, `SIGIL_DWT_macOS.zip`, or `SIGIL_DWT_Linux.zip`).
3. Extract the ZIP **completely** (Windows: right-click → Properties → *Unblock* → Extract All before running anything).
4. **Windows** — copy the whole `DWT Steganography.vst3` **folder** (the one containing `Contents\x86_64-win\`) into:
   - `C:\Program Files\Common Files\VST3`
   
   The resulting path must be `C:\Program Files\Common Files\VST3\DWT Steganography.vst3\Contents\x86_64-win\DWT Steganography.vst3`.
   **Keep the `.dll` files that are inside `Contents\x86_64-win` together with the plugin** — `onnxruntime.dll`, `msvcp140.dll` and `vcruntime140*.dll` are hard dependencies: if Windows cannot find them next to the binary, the plugin simply refuses to load ("failed to load" in the DAW, or the standalone closes immediately).
5. **macOS / Linux** — place the `.vst3` bundle in `/Library/Audio/Plug-Ins/VST3` or `~/.vst3` (`/usr/lib/vst3`).
6. Alternatively, launch the standalone executable from the `Standalone` folder included in the ZIP (all required DLLs sit next to the `.exe`) to use it without a DAW.

> **Windows requirements:** Windows 10 (1809 or newer) or Windows 11, **64-bit**. No Visual C++ Redistributable and no installer are needed — the runtime DLLs are shipped inside the ZIP. See [`INSTALL_WINDOWS.txt`](INSTALL_WINDOWS.txt:1) for details and troubleshooting.

---

## 🛠️ Build Instructions

This project uses CMake and requires **Visual Studio 2022** on Windows (or equivalent on macOS).
The ONNX Runtime CPU build (v1.17.1) is downloaded automatically from **nuget.org** (`Microsoft.ML.OnnxRuntime`) via `FetchContent`, and the required runtime DLL / dylib / `.so` is copied next to each binary after the build, so the artefacts are self-contained.

For offline builds, or to use a different ONNX Runtime, point CMake at an extracted SDK instead of downloading it:

```bash
cmake -B build -DONNXRUNTIME_DIR=/path/to/onnxruntime-win-x64-1.17.1
```

```bash
# Clone the repository
git clone https://github.com/manwell47/sigil-dwt.git
cd sigil-dwt

# Create build directory
mkdir build
cd build

# Generate and compile
cmake ..
cmake --build . --config Release
```

The resulting VST3 plugin can be found in `build/SteganographyPlugin_artefacts/Release/VST3/`.

---

## 📄 License & Legal

*   Code authored for SIGIL DWT is provided under the **MIT License**.
*   **[ONNX Runtime](https://onnxruntime.ai/)**: MIT License (Microsoft Corporation).
*   **[JUCE Framework](https://juce.com/)**: GPLv3 / Commercial License (Raw Material Software).
