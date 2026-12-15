---
name: omari
description: Inspect MRI scans (NIfTI .nii/.nii.gz, DICOM series) from the command line with omari, without a display. Describe a scan's size, voxel spacing, position, value range, acquisition details and DICOM series, measure the voxels in a region of a slice, and save any slice as a PNG to look at, alone or with a second scan drawn over it. Use when asked about an MRI scan, a NIfTI or DICOM file, or to show a slice of one.
---

# Omari

Omari is an MRI viewer. Its commands need no display, exit 0 or 1 with the reason on stderr, and take `--json`. They only read: the scan, and the measurements the viewer saved beside it.

A scan is a NIfTI file (`.nii`, `.nii.gz`), any DICOM file of a series (the rest is gathered from its folder), or a folder holding DICOM series (searched through its subfolders).

## Describe a scan

```sh
omari info scan.nii.gz --json
omari info path/to/study/ --json
```

Gives `description` and `modality` (empty when the file has none), `size` (voxels along x, y, z), `voxel_mm`, `volumes` (more than 1 for a time series), `slices` per plane, `min` and `max`, the default `window`, and for DICOM every `series` found, with `open` marking the one described. A folder opens on its largest series; pass `--series <id>` for another.

Scans are turned to the patient: x runs to the left, y to the back, z to the head. `oriented` is false when the file doesn't say how it lies. `origin_mm` is where the centre of voxel 0,0,0 lies in the patient, in millimeters along the same axes (DICOM's LPS), or null when the file doesn't say; without `--json` it is the `Voxel 0,0,0 at` line.

`details` holds what the file says about the patient, the study and the acquisition, each only when present: `patient-name`, `patient-id`, `patient-sex`, `patient-age`, `patient-birth-date`, `study-date`, `study-time`, `study-description`, `series-description`, `description`, `protocol`, `modality`, `sequence`, `tr`, `te`, `ti` (ms), `flip-angle` (degrees), `echo-train`, `averages`, `pixel-bandwidth` (Hz per pixel), `slice-thickness`, `slice-gap` (mm), `field-strength` (T), `coil`, `contrast-agent`, `body-part`, `patient-position`, `data-type`, `space`, `intent`, `aux-file`, `manufacturer`, `model`, `institution`. Values are plain text: numbers without units, dates as `yyyy-MM-dd`, several values joined by ` / `. Without `--json`, they follow the other lines as `key: value`.

## Save a slice to look at

```sh
omari export scan.nii.gz slice.png --json
omari export study/ slice.png --plane sagittal --slice 40 --series 1.2.840...
```

`--plane` is `axial` (default), `coronal` or `sagittal`; `--slice` counts from 1 and defaults to the middle; `--volume` picks a volume of a time series. `--window` and `--level` set the range of values shown, in the scan's own units; by default it is the range that shows most of the scan well. The PNG has square pixels and follows radiological convention: the patient's right is on the left of the picture.

To look through a scan, export a few slices across a plane and read the PNGs.

## Compare two scans

```sh
omari export t1.nii.gz overlay.png --overlay flair.nii.gz --json
omari export study/ overlay.png --series 1.2.840... --overlay study/ --overlay-series 1.2.840... --opacity 70
```

`--overlay` draws a second scan (T2 or FLAIR over T1, after contrast over before) over the slice: it is put on the first scan's grid through where each lies in the patient, oblique scans included, and drawn from black through red and yellow to white in its own default window, see-through where it is darker than that window. `--opacity` is 0 to 100 (default 50); `--overlay-series` picks the second scan's DICOM series. Of a time series, the second's first volume is used. `overlay.lined_up_by` is `position`, or `centers` when the two scans don't both say where they lie, and then they may not truly line up. Scans that don't overlap at all fail.

## Measure a region

```sh
omari stats scan.nii.gz --plane axial --slice 40 --center 120,96 --radius 10 --json
omari stats scan.nii.gz --plane coronal --slice 128 --center 80,60 --radius 12,8 --volume 3
```

`--center` and `--radius` are required; `--slice` defaults to the middle, `--series` picks a DICOM series. Gives `count`, `mean`, `sd`, `min` and `max` of the voxels whose centres lie inside the ellipse, and its `area_mm2`. `--center` is column,row and `--radius` is across,down (one number for both), in the slice's pixels as `export` lays it out before squaring them: one pixel per voxel, column 0 on the left, row 0 at the top, the head at the top of a coronal or sagittal slice. `--slice` and `--volume` count from 1.

## Measurements saved in the viewer

```sh
omari measurements scan.nii.gz --json
omari measurements study/ --series 1.2.840... --json
```

The viewer saves its rulers, angles and regions (on `Ctrl+S` only) in a file beside the scan: `<scan>.omari.json` for NIfTI, `series-<hash>.omari.json` in the series' folder for DICOM. `measurements` gives `file`, `exists`, and `measurements`, each with `kind` (`ruler`, `angle`, `region`), `plane`, `slice` (from 1) and `points` (`[column, row]` in the slice's pixels, as `stats` takes them: a ruler's two ends, an angle's end, vertex and end, a region's opposite corners), and its numbers worked out from the scan: `length_mm`, `degrees`, or a region's `count`, `mean`, `sd`, `min`, `max` and `area_mm2` in the first volume. `skipped` counts measurements in the file that don't fit the scan, which are left out. A damaged file, one from a newer omari, or one of a scan with another grid fails. `info --json` has `measurements` with the `file`, its `count`, and `error` (null, or `json`, `grid`, `version`, `too-large`, `unreadable`, `partial`).

## Limits

Omari is for looking, not diagnosis. It doesn't read NIfTI-2, color images, or big-endian, deflated, MPEG and HTJ2K DICOM. Lossy JPEG, JPEG 2000 and JPEG-LS DICOM need `ffmpeg`.

## The window

`omari scan.nii.gz` (or `omari open scan.nii.gz`) opens the viewer, and `omari t1.nii.gz flair.nii.gz` opens it comparing the two; it never returns until closed, so don't run it from an agent's shell.
