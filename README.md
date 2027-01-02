# SplitAmp EQ

A lightweight, native **Windows 10/11 (x64) C++20** audio equalizer, amplifier, **L/R active crossover**, and **3D Surround Sound** processor for active Windows playback devices, including USB and Bluetooth speakers and headphones.

## Features
- **Per-Channel Sound Dedication (LR4 24 dB/oct Crossover):** Route `Stereo`, `Mono Sum (L+R)`, `Left Only`, or `Right Only` into each channel independently and assign each channel as **Full Range**, **Bass (Low-Pass)**, **Midrange (Band-Pass)**, or **Treble / Tweeter (High-Pass)** (e.g., Left = Bass, Right = Treble).
- **10-Band Independent Equalizer:** ISO bands (`31 Hz` – `16 kHz`, `-12 dB` to `+12 dB`) separately tunable for Left and Right or linked together.
- **Amplifier & Speaker Support:** Master preamp (`-12` to `+18 dB`), `90 Hz` bass boost shelf (`0` to `+12 dB`), per-channel gain trim, mute, phase invert, and a smooth **Soft Limiter** to prevent harsh clipping. Active Bluetooth playback devices are available as output devices; connect them in Windows first.
- **3D Surround Sound:** Mid/Side stereo widener + band-limited (`220 Hz`–`4.2 kHz`) Haas micro-delay room ambience for spacious sound without muddying the bass.
- **Live Visual Feedback:** Real-time double-buffered frequency response graph (Left = amber, Right = cyan), surround/bypass badges, and Peak/RMS output meters with clip lamps.
- **Save All to Device & Auto-Start in Background:** Persists all settings, EQ, surround, and selected devices to `%APPDATA%\SplitAmpEQ\SplitAmpEQ.ini`. Closing (`X`) minimizes to the **System Tray** in low-resource background mode (~2 MB RAM, UI timer paused), and optional **`Start with Windows (background)`** launches silently via `--background`.
- **Equalizer APO Export:** One-click `.txt` config export for system-wide processing on supported playback devices.

The Live WASAPI engine processes audio from a separately selected input/loopback source to the selected output device. To process ordinary system playback without routing it through another input, use Equalizer APO sync/export when Equalizer APO supports the selected endpoint. Bluetooth adds its normal wireless playback latency.

## Build (Windows 10/11 + Visual Studio 2022)
```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
.\build\Release\dsp_test.exe
.\build\Release\SplitAmpEQ.exe
```

## License
MIT
