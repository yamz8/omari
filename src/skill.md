---
name: omari
description: Inspect MRI scans (NIfTI .nii/.nii.gz, DICOM series) from the command line with omari, without a display. Describe a scan's size, voxel spacing, value range and DICOM series, and save any slice as a PNG to look at. Use when asked about an MRI scan, a NIfTI or DICOM file, or to show a slice of one.
---

# Omari

Omari is an MRI viewer. Its commands need no display, exit 0 or 1 with the reason on stderr, and take `--json`. They only read the scan.

A scan is a NIfTI file (`.nii`, `.nii.gz`), any DICOM file of a series (the rest is gathered from its folder), or a folder holding DICOM series (searched through its subfolders).

## Describe a scan

```sh
omari info scan.nii.gz --json
omari info path/to/study/ --json
```

Gives `size` (voxels along x, y, z), `voxel_mm`, `volumes` (more than 1 for a time series), `slices` per plane, `min` and `max`, the default `window`, and for DICOM every `series` found, with `open` marking the one described. A folder opens on its largest series; pass `--series <id>` for another.

Scans are turned to the patient: x runs to the left, y to the back, z to the head. `oriented` is false when the file doesn't say how it lies.

## Save a slice to look at

```sh
omari export scan.nii.gz slice.png --json
omari export study/ slice.png --plane sagittal --slice 40 --series 1.2.840...
```

`--plane` is `axial` (default), `coronal` or `sagittal`; `--slice` counts from 1 and defaults to the middle; `--volume` picks a volume of a time series. `--window` and `--level` set the range of values shown, in the scan's own units; by default it is the range that shows most of the scan well. The PNG has square pixels and follows radiological convention: the patient's right is on the left of the picture.

To look through a scan, export a few slices across a plane and read the PNGs.

## Limits

Omari is for looking, not diagnosis. It doesn't read NIfTI-2, color images, or big-endian, deflated, MPEG and HTJ2K DICOM. Lossy JPEG, JPEG 2000 and JPEG-LS DICOM need `ffmpeg`.

## The window

`omari open scan.nii.gz` opens the viewer; it never returns until closed, so don't run it from an agent's shell.
