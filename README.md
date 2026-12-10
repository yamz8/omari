# Omari

![Omari showing an axial slice of a made-up phantom scan](docs/screenshot.png)

A viewer for MRI scans on [Omarchy](https://omarchy.org). It opens a scan, shows it in the axial, coronal, and sagittal planes, and lets you walk through the slices and adjust brightness and contrast from the keyboard. It only ever reads your files.

Omari is for looking at scans, not for diagnosis.

## What it opens

- **NIfTI-1** volumes, `.nii` and `.nii.gz`, in either byte order. Of a time series or a diffusion set, the first volume is shown.
- **DICOM** series, uncompressed (implicit or explicit little endian, 8 or 16 bits). Open any file of a series and Omari gathers the rest from the same folder; open or drop a folder and it shows the largest series inside.

Scans are turned to the patient using the orientation in the file, and shown in radiological convention: the patient's right is on the left of the screen, and the letters at the edges say which side is which.

Compressed DICOM (JPEG, JPEG 2000, JPEG-LS, RLE), color images, and NIfTI-2 aren't read yet; Omari says so in the window.

## Shortcuts

| Key | Action |
| --- | --- |
| `O` | Open a scan |
| `1` `2` `3` | Axial, coronal, sagittal |
| `Tab` | Next plane |
| `↑` `↓` (or `K` `J`, or the wheel) | Next or previous slice |
| `PgUp` `PgDn` | Ten slices at a time |
| `Home` `End` | First or last slice |
| `Space` | Play through the slices, or pause |
| `B` `Shift+B` (or drag up and down) | Brighter or darker |
| `C` `Shift+C` (or drag sideways) | More or less contrast |
| `R` | Reset brightness and contrast |
| `?` | Show or hide the shortcuts |
| `Q` | Quit |

`omari scan.nii.gz` or `omari path/to/series/` opens a scan from the terminal.

## Building

```sh
bin/build                                # cmake into build/
bin/test                                 # builds, then runs the tests offscreen
cmake --install build --prefix ~/.local  # puts it in the app launcher
```

It needs `cmake`, a C++ compiler, `qt6-base`, `qt6-declarative`, `qt6-svg`, `qt6-wayland`, and `zlib`, all part of Omarchy.

## License

MIT. The portal file picker is adapted from [Omacut](https://github.com/omacom/omacut).
