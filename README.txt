============================================================
  AUDIO REACTIVE IMAGE & VIDEO GLITCH VISUALIZER (VyGlitcher)
============================================================

QUICK START
------------------------------------------------------------
1. Make sure "ffmpeg.exe" and "ffprobe.exe" are located in
   the same folder as "main.exe".
2. Launch "main.exe".
3. Drag and drop an image (.png, .jpg, .jpeg, .bmp, .tga,
   .webp) or a video file (.mp4, .mkv, .mov, .avi, .webm,
   .m4v, .gif) directly into the window, or press [V] to
   enable your webcam.

CONTROLS & COMMANDS
------------------------------------------------------------
Afterimage / Visual Effects:
  [N] (hold)           Activates the ghost/silhouette
                       afterimage effect for as long as the
                       key is held down.
  [G]                  Toggles the glitch effect bypass on/off.
  [M]                  Cycles the target mode (SUBJECT /
                       BACKGROUND / ALL).
  [B]                  Cycles the active audio frequency bands
                       (ALL / LOWS / HIGHS).
  [P]                  Shows / hides telemetry pointers and
                       tracking lines.
  [R]                  Resets the visualizer state and image.

Video / Webcam / Audio Sources:
  [V]                  Enables / disables the webcam.
  [C]                  Switches webcam (while camera is active).
  [SPACE]              Pauses / resumes video file playback.
  [X]                  Stops video / webcam playback.
  [A]                  Cycles audio input device or source.

Audio Threshold & Window:
  [UP] / [DOWN]        Increases / decreases the audio
                       reactivity threshold.
  [MOUSE WHEEL]        Fine-tunes the audio threshold.
  [H]                  Shows / hides the on-screen HUD and
                       controls.
  [F] / [F11] /        Toggles borderless fullscreen mode.
  [ALT + ENTER]

NOTES
------------------------------------------------------------
- The application automatically looks for "ffmpeg.exe" and
  "ffprobe.exe" in its own directory first, falling back to
  the system PATH if not found locally.