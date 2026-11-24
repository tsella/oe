# Direct I²S + ES8311 Audio Driver & Hardened Voice Pack

**Files**: [`components/oe_es8311/include/oe_es8311.h`](../../components/oe_es8311/include/oe_es8311.h), [`components/oe_es8311/src/oe_es8311.cpp`](../../components/oe_es8311/src/oe_es8311.cpp)

To eliminate Waveshare BSP and `esp_codec_dev` dependencies without sacrificing Hebrew spoken time or the vintage mechanical clock chime, audio playback was rewritten directly on ESP-IDF's `driver/i2s_std.h` and `driver/i2c_master.h`.

---

## 1. Critical Startup Sequence (Clock-Before-I²C Rule)

The Everest **ES8311** internal state machine (CSM) requires an active master clock (`MCLK`) before latching I²C configuration writes:

1. **Mute Power Amplifier First**: `PA_CTRL` (**GPIO 46**, NS4150B enable) is initialized `LOW` to prevent boot-time speaker pops.
2. **Start I²S Master Clocks First**:
   * Initializes `I2S_NUM_0` TX at **`16,000 Hz`**, 16-bit Stereo Philips I²S, `I2S_MCLK_MULTIPLE_256` (**`4.096 MHz` MCLK**).
   * Automatically routes `I2S_MCLK` to **`GPIO 16`** on Waveshare **`-1.75C`** (cased, no `TCA9554`) or **`GPIO 42`** on bare **`-1.75`** (`BCLK=9`, `WS=45`, `DOUT=8`).
   * Enables the I²S channel and waits `15 ms` for clock stabilization.
3. **Direct ES8311 I²C Init (`0x18`)**:
   * Acquires the shared I²C bus mutex (`board_i2c_lock`) and writes the minimal 22-register 16 kHz / 4.096 MHz DAC setup (`0x00` soft reset → `0x80` CSM on, `0x01=0x3F` external MCLK, `0x02=0x00`/`0x05=0x00` dividers for 256×Fs, `0x09/0x0A=0x0C` 16-bit Philips I²S, `0x0D=0x01`/`0x0E=0x02`/`0x12=0x00`/`0x13=0x10` analog & DAC power-up, `0x31=0x00` unmute, `0x32` digital volume, `0x37=0x08` soft ramp).
   * Verified register readback at boot: `00:80 01:3F 31:00 32:C3 37:08`.

---

## 2. Pop-Free PA Gating & Zero UI Frame Impact

* `PA_CTRL` (`GPIO 46`) is pulled `HIGH` only for the duration of active speech/chime playback (with a `15 ms` warm-up delay and trailing silence flush to drain the I²S DMA ringbuffer), then pulled `LOW` immediately afterward to eliminate idle Class-D amp hiss and save `~8 mA` on battery.
* Both Hebrew speech (`hal_audio_play_tokens`) and the synthesized Westminster chime (`hal_audio_play_chime`) run on a dedicated async FreeRTOS task while writing 256-frame stereo chunks (`1 KB`) from internal stack RAM.
* **Measured impact on 60 FPS UI**: Even while actively speaking Hebrew time over I²S, the Clock Face continues running at **`avg=0.26 ms, max=0.33 ms, slow(>16ms)=0`**.

---

## 3. Hardened Flash-Mapped `WSMV` Voice Pack & Fast Chime Synth

* **Zero-Copy Flash Memory Mapping**: The `voice` partition (`0x400000`, `4 MB`) is mounted via `esp_partition_mmap()` and strictly validated before use (`voice_pack_validate()` checks header size, `"WSMV"` magic, non-zero table dimensions, 64-bit bounds overflow, 16-bit PCM offset alignment `(offset & 1) == 0`, and unmaps on failure).
* **Complex-Phasor Bell Synthesis**: The vintage Westminster chime (`hal_audio_play_chime`) pre-renders its 4 bronze bell notes (5 harmonic partials each) into PSRAM once using complex phasor recurrence (`re' = re*m_re - im*m_im`)—avoiding `sinf`/`expf` inside the 56,000-sample audio loop.
