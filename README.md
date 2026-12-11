# Omari

![Omari showing a sagittal slice of a T1 head scan](docs/screenshot.png)

A viewer for MRI scans on [Omarchy](https://omarchy.org). It opens a scan, shows it in the axial, coronal, and sagittal planes, and lets you walk through the slices, adjust brightness and contrast, zoom in, measure distances, and save a slice as a picture, all from the keyboard. It only ever reads your scans.

Omari is for looking at scans, not for diagnosis.

**[See the demo](docs/demo.md)**: every feature, step by step, on real scans.

[![Omari on the Omarchy desktop, with a ruler across a brain tumor reading 46.9 mm](docs/demo/desktop.png)](https://github.com/yamz8/omari/releases/download/v0.2.1/omari-tumor-demo.mp4)

**[Watch it on the desktop](https://github.com/yamz8/omari/releases/download/v0.2.1/omari-tumor-demo.mp4)** (one minute): finding a tumor in a head scan and measuring it in all three planes.

## What it opens

- **NIfTI-1** volumes, `.nii` and `.nii.gz`, in either byte order. A time series or a diffusion set opens with every volume, and `[` and `]` step through them.
- **DICOM** series, 8 or 16 bits: uncompressed, RLE and lossless JPEG by itself, and lossy JPEG, JPEG 2000 and JPEG-LS through `ffmpeg`. Open any file of a series and Omari gathers the rest from the same folder; open or drop a folder and it shows the largest series inside. `S` lists every series it found, to open another. A time series (a functional run, a diffusion set) opens with all its volumes.

Scans are turned to the patient using the orientation in the file, and shown in radiological convention: the patient's right is on the left of the screen, and the letters at the edges say which side is which.

Color images, NIfTI-2, big-endian and deflated DICOM, and MPEG or HTJ2K aren't read; Omari says so in the window.

## Shortcuts

| Key | Action |
| --- | --- |
| `O` | Open a scan |
| `S` | Choose another series |
| `1` `2` `3` | Axial, coronal, sagittal |
| `Tab` | Next plane |
| `↑` `↓` (or `K` `J`, or the wheel) | Next or previous slice |
| `PgUp` `PgDn` | Ten slices at a time |
| `Home` `End` | First or last slice |
| `[` `]` | Previous or next volume of a time series |
| `Space` | Play through the slices, or pause |
| `B` `Shift+B` (or drag up and down) | Brighter or darker |
| `C` `Shift+C` (or drag sideways) | More or less contrast |
| `R` | Reset brightness and contrast |
| `+` `-` `0` (or `Ctrl` and the wheel) | Zoom in, zoom out, fit |
| `Shift` and the arrows (or drag with the right button) | Move a zoomed slice |
| `M` | Measure a distance: drag a ruler (`Esc` to stop) |
| `A` | Measure an angle: drag one arm to the vertex, then click the other |
| `G` | Measure the values in an ellipse: drag across it (`Shift` for a circle) |
| `Del` (or `Backspace`) `Shift+Del` | Remove the selected measurement, or all of them |
| `Ctrl+C` | Copy the measurements as a table, for a spreadsheet |
| `E` | Save the slice as a PNG |
| `?` | Show or hide the shortcuts |
| `Q` | Quit |

Moving the pointer over the slice shows the voxel under it and its value.

Measurements stay on the slice they were drawn on, in the single view and in the three planes, until they are removed or another scan opens; they aren't saved. A region shows the mean, standard deviation, range, area and voxel count of the voxels inside it, for the volume of a time series that is showing. With a tool on, a click on a measurement's label or handle selects it, and dragging a handle adjusts it.

## From the terminal

`omari scan.nii.gz` or `omari path/to/study/` opens the viewer on a scan. These commands need no display, take `--json`, and exit 0 or 1 with the reason on stderr:

```sh
omari info study/                     # size, voxels, value range, every series
omari export study/ slice.png --plane sagittal --slice 40
omari skill install                   # teach your coding agents to use them
```

## Building

```sh
bin/build                                # cmake into build/
bin/test                                 # builds, then runs the tests offscreen
cmake --install build --prefix ~/.local  # puts it in the app launcher
```

It needs `cmake`, a C++ compiler, `qt6-base`, `qt6-declarative`, `qt6-svg`, `qt6-wayland`, `zlib`, and `ffmpeg` (for compressed DICOM, and for the tests), all part of Omarchy.

## License

MIT. The portal file picker is adapted from [Omacut](https://github.com/omacom/omacut).
