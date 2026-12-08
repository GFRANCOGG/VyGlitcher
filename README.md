# VyGlitcher

Real-time audio-reactive image, video, and webcam glitch visualizer written in C with **raylib**.

VyGlitcher analyzes live audio frequency bands and drives subject/background segmentation, edge-tracked telemetry pointers, slice/block displacement, and a hold-to-trigger ghost silhouette afterimage.

---

## Download & Quick Start (Windows)

1. Go to the [**Releases**](https://github.com/GFRANCOGG/VyGlitcher/releases) page and download **`VyGlitcher_v1.0.0_win64.zip`**.
2. Extract all files into the same folder (`VyGlitcher.exe`, `ffmpeg.exe`, `ffprobe.exe`, and `README.txt`).
3. Run **`VyGlitcher.exe`** *(if Windows SmartScreen shows a warning for an unsigned executable, click **More info** -> **Run anyway**)*.
4. Drag and drop an image (`.png`, `.jpg`, `.jpeg`, `.bmp`, `.tga`, `.webp`) or a video (`.mp4`, `.mkv`, `.mov`, `.avi`, `.webm`, `.m4v`, `.gif`) into the window, or press **`V`** to start your webcam.

---

## Controls

| Key | Action |
| :--- | :--- |
| **`N`** *(hold)* | Activates the ghost / silhouette afterimage while held down |
| **`G`** | Toggles glitch effect bypass on/off |
| **`M`** | Cycles target mode (`SUBJECT` / `BACKGROUND` / `ALL`) |
| **`B`** | Cycles active audio frequency bands (`ALL` / `LOWS` / `HIGHS`) |
| **`P`** | Shows / hides telemetry pointers and tracking lines |
| **`R`** | Resets visualizer state and image |
| **`V`** | Enables / disables webcam input |
| **`C`** | Switches webcam (while camera is active) |
| **`SPACE`** | Pauses / resumes video file playback |
| **`X`** | Stops video / webcam playback |
| **`A`** | Cycles audio input device or loopback source |
| **`UP`** / **`DOWN`** | Adjusts audio reactivity threshold |
| **`Mouse Wheel`** | Fine-tunes audio reactivity threshold |
| **`H`** | Shows / hides the on-screen HUD |
| **`F`** / **`F11`** / **`Alt+Enter`** | Toggles borderless fullscreen |

---

## Building from Source

Requires **GCC** (C99) and **raylib**:

```bash
gcc -o VyGlitcher.exe *.c -O3 -std=c99 -Wall -Wshadow -lraylib -lopengl32 -lgdi32 -lwinmm -lshcore -lole32 -luuid -lkernel32 -Wl,-subsystem,windows
