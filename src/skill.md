---
name: omari
description: Inspect MRI scans (NIfTI .nii/.nii.gz, DICOM series) from the command line with omari, without a display. Describe a scan's size, voxel spacing, position, value range, acquisition details and DICOM series, measure the voxels in a region of a slice or the volume of an organ or a lesion grown from one voxel, save any slice as a PNG to look at, picture the whole scan in 3D, alone or with a second scan drawn over it, fit a second scan to the first when the patient moved between them, and leave measurements with a note on each where the viewer shows them. Use when asked about an MRI scan, a NIfTI or DICOM file, to show a slice of one, or to measure something in one and show it in the viewer.
---

# Omari

Omari is an MRI viewer. Its commands need no display, exit 0 or 1 with the reason on stderr, and take `--json`. They never change a scan. All but one only read: the scan, and the measurements saved beside it. `measure` is the one that writes, and only the file of measurements beside the scan. The pictures `export` and `render` write are PNGs and must be named `.png`, which keeps them off a scan. `--series` takes a series' `id` from `info`, or its `number` where only one series has it; a series that isn't there is an error, not another series read instead, and so is `--series` given with a NIfTI file.

A scan is a NIfTI file (`.nii`, `.nii.gz`), any DICOM file of a series (the rest is gathered from its folder), or a folder holding DICOM series (searched through its subfolders).

## Describe a scan

```sh
omari info scan.nii.gz --json
omari info path/to/study/ --json
```

Gives `description` and `modality` (empty when the file has none), `size` (voxels along x, y, z), `voxel_mm` (null along an axis whose size the file doesn't give), `volumes` (more than 1 for a time series), `slices` per plane, `min` and `max`, the default `window`, `file_windows` (the ranges the file itself asks to be shown with, each a `name`, `width` and `level` for `export --window` and `--level`), and for DICOM every `series` found, with `open` marking the one described. A folder opens on its largest series; pass `--series <id>` for another.

Scans are turned to the patient: x runs to the left, y to the back, z to the head. `oriented` is false when the file doesn't say how it lies. `origin_mm` is where the centre of voxel 0,0,0 lies in the patient, in millimeters along the same axes (DICOM's LPS), or null when the file doesn't say; without `--json` it is the `Voxel 0,0,0 at` line.

`details` holds what the file says about the patient, the study and the acquisition, each only when present: `patient-name`, `patient-id`, `patient-sex`, `patient-age`, `patient-birth-date`, `study-date`, `study-time`, `study-description`, `series-description`, `description`, `protocol`, `modality`, `sequence`, `tr`, `te`, `ti` (ms), `flip-angle` (degrees), `echo-train`, `averages`, `pixel-bandwidth` (Hz per pixel), `slice-thickness`, `slice-gap` (mm), `field-strength` (T), `coil`, `contrast-agent`, `body-part`, `patient-position`, `data-type`, `space`, `intent`, `aux-file`, `manufacturer`, `model`, `institution`. Values are plain text: numbers without units, dates as `yyyy-MM-dd`, several values joined by ` / `. Without `--json`, they follow the other lines as `key: value`.

## Save a slice to look at

```sh
omari export scan.nii.gz slice.png --json
omari export study/ slice.png --plane sagittal --slice 40 --series 1.2.840...
```

`--plane` is `axial` (default), `coronal` or `sagittal`; `--slice` counts from 1 and defaults to the middle; `--volume` picks a volume of a time series. `--window` and `--level` set the range of values shown, in the scan's own units; by default it is the range that shows most of the scan well. The PNG has square pixels and follows radiological convention: the patient's right is on the left of the picture.

`--annotate` draws the measurements saved beside the scan (see below) and the letters of the patient's sides on the slice, scaled up to at least 1024 pixels so they read; `measurements` in the JSON is how many are on that slice.

To look through a scan, export a few slices across a plane and read the PNGs.

## Picture the scan in 3D

```sh
omari render scan.nii.gz head.png --json
omari render scan.nii.gz head.png --azimuth 150 --elevation 30 --style whole --size 1280x960
omari render scan.nii.gz lesion.png --style see-through --mark segmentation.nii.gz
```

Draws the patient's surface, lit, as seen from `--azimuth` degrees around the head-foot axis (0 faces the patient, 90 is from the patient's left, 180 from behind; default 35) and `--elevation` degrees above (-89 to 89, default 15). The patient's left is on the right of the picture when seen from the front, as it would be standing before them. `--zoom` enlarges (default 1 fits the whole scan), `--size` is the PNG's width and height (default `1024x1024`), `--background` its color.

`--style` is `cut` (default), `whole`, `see-through` or `cut-see-through`. A cut picture has the part nearest the eye taken away along the three planes through `--point x,y,z` (a voxel counted from 1, by default the middle), and the cut faces show the scan's values as slices do, through `--window` and `--level`. To see a structure, put `--point` on it and look from the side it is nearest. `see-through` leaves a faint shell.

`--measured` draws the volumes saved beside the scan (by `measure --grow`, or in the viewer) in the highlight color instead, as the window does; `measured_volumes` is how many, and it doesn't go with `--mark`.

`--mark` takes a second scan, such as a segmentation, put on the first scan's grid as an overlay is, and draws its voxels above zero, whatever their value (a mask of ones, a label map, a map of likelihoods), in `--highlight` (a color): tinted on cut faces, and as a solid thing through a see-through shell. `marked_voxels` is how many there are.

The surface is where the values rise from air to tissue, found from the scan itself, so it suits scans of a head or a body with air around; a scan of fewer than 8 voxels along an axis, or with nothing to tell from air, fails. Of a time series `--volume` picks the volume. A scan that doesn't say how it lies (`oriented` false) is drawn along its own axes, and its sides may be swapped.

## Compare two scans

```sh
omari export t1.nii.gz overlay.png --overlay flair.nii.gz --json
omari export study/ overlay.png --series 1.2.840... --overlay study/ --overlay-series 1.2.840... --opacity 70
```

`--overlay` draws a second scan (T2 or FLAIR over T1, after contrast over before) over the slice: it is put on the first scan's grid through where each lies in the patient, oblique scans included, and drawn from black through red and yellow to white in its own default window, see-through where it is darker than that window. `--opacity` is 0 to 100 (default 50); `--overlay-series` picks the second scan's DICOM series. Of a time series, the second's first volume is used. `overlay.lined_up_by` is `position`, or `centers` when the two scans don't both say where they lie, and then they may not truly line up. Scans that don't overlap at all fail.

`--register` fits the second to the first by the pictures before drawing it, as `register` below does; `overlay.lined_up_by` is then `fit` and `overlay.fit` holds the fit. When it can't fit them it says why on stderr, writes nothing and exits 1. When nothing fits better than where the files place the second (`no-gain`), it draws it there and exits 0.

## Fit a second scan to the first

```sh
omari register t1.nii.gz t2.nii.gz --json
omari register study/ study/ --series 1.2.840... --second-series 1.2.840... --json
```

For a patient who moved between two scans: it finds the rigid movement (three shifts, three turns) of the second, from where the files place it (or from the centres, when they don't say where they lie, `started_from` `centers`), that lays it best on the first. It judges by normalized mutual information, so any two contrasts of the same head fit (T1, T2, FLAIR, a functional or diffusion run, whose first volume is used). It takes a second or two.

Gives `fitted`, `shift_mm` (how far the first's centre moved, along left, posterior, superior), `distance_mm`, `rotation_degrees` (about those axes, applied about x then y then z, around `centre_mm`, the first's centre), `angle_degrees` (the whole turn), `matrix` (4 by 4, taking a point of the first in millimeters, LPS, to where the second's file places the same anatomy), `score.before` and `score.after` (1 when the two say nothing of each other, up to 2), `overlap` (the part of the first the second covers) and `seconds`.

It exits 1, with `fitted` false, `reason`, and the movement all zero, when it can't fit them: `no-gain` (nothing fits better than where the files place it, as when the scans are already lined up), `overlap` (too little of the two overlaps), `bounds` (the best fit was at the edge of its search, 50 mm or 30 degrees), `unrelated` (the pictures share too little to place one on the other, as for noise) or `flat` (one is blank).

The fit is rigid: it moves the head as one piece. It can't follow a brain that changed, a jaw or neck that moved apart from the skull, or the stretching of functional and diffusion scans along one direction, and then its best compromise can be millimeters off in places. Export an overlay with `--register` and look at it before relying on the fit.

## Measure a region

```sh
omari stats scan.nii.gz --plane axial --slice 40 --center 120,96 --radius 10 --json
omari stats scan.nii.gz --plane coronal --slice 128 --center 80,60 --radius 12,8 --volume 3
```

`--center` and `--radius` are required; `--slice` defaults to the middle, `--series` picks a DICOM series. Gives `count`, `mean`, `sd`, `min` and `max` of the voxels whose centres lie inside the ellipse, and its `area_mm2`, which is null when the file doesn't say how large its pixels are; `area_px2` then has it in pixels. `--center` is column,row and `--radius` is across,down (one number for both), in the slice's pixels as `export` lays it out before squaring them: one pixel per voxel, column 0 on the left, row 0 at the top, the head at the top of a coronal or sagittal slice. `--slice` and `--volume` count from 1. An ellipse with no voxel inside it (off the slice, or smaller than a voxel between two centres) exits 1 and says how many columns and rows the slice has.

## Measure a volume

```sh
omari stats scan.nii.gz --grow 62,169,197 --json
omari stats scan.nii.gz --grow 62,169,197 --tolerance 2 --volume 3
```

`--grow` takes one voxel inside something (a tumor, a cyst, a ventricle) as x,y,z counted from 1, as `info` gives the `size` and the viewer names the voxel under the pointer. On an axial slice x is the column + 1 and y the row + 1 of `export`'s picture before squaring, and z the slice. A region is grown from it in three dimensions, through neighbours for as long as the step from one voxel to the next (in the scan lightly smoothed) is no more than the tolerance, so it stops at the thing's edge and follows it through every slice. Gives `volume_mm3` (null where the file doesn't give the voxel's size along every axis; `volume_voxels` then has it in voxels: never report that as a volume), `count` (voxels), `mean`, `sd`, `min`, `max`, the `tolerance` used, whether it was `automatic`, and `capped`. A region holds no more than a third of the scan or 1.5 million voxels, before its edge voxels and what it encloses are counted in: asked for a `--tolerance` that would take in more, it gives the largest region short of that, `capped` is true, `tolerance` is the smaller one the region is whole at, `tolerance_asked` the one given, and stderr says so. Such a region is not what was asked for: it may be the thing alone, where the next step would run on through what surrounds it, or far more than the thing, so say that the tolerance was cut and judge it by its `count` and a picture (`export --annotate` after saving, or `render --mark`). Where the voxel lies in one value that runs on through the scan (the zero background of a skull-stripped brain, one label of a label map larger than the cap) it exits 1 at any tolerance: there is no one thing there to measure. `--grow` goes with `--tolerance`, `--volume` and `--series` only.

Without `--tolerance`, it is worked out from the scan: the largest before the region breaks out into its surroundings. It exits 1 when nothing stands out there (air, tissue that runs on without an edge such as white matter): then give a `--tolerance`, a small number of the scan's own units (a fiftieth to a hundredth of the brain's values is typical), and raise it to take in more. The volume is an estimate: a voxel on the thing's edge holds part of it and counts whole when it is more like the thing than like what lies beyond, which evens out to within a tenth or so for something a few voxels across and closer for something larger, in a clean scan and a noisy one alike. And it is from edges in one scan, not a segmentation a radiologist drew: save it in the viewer and `export --annotate` slices through it in all three planes to look at where its outline lies before relying on the number.

## One voxel across the volumes

```sh
omari stats bold.nii.gz --voxel 32,40,18 --json
```

`--voxel` takes the place of the ellipse and gives one voxel's `values`, one for each volume of a time series in order (one value for a single volume); it takes none of the ellipse's options, nor `--volume`. It is x,y,z in the scan's grid, each counted from 1, as the window's readout names a voxel; `info` gives the grid's size.

## Measurements saved in the viewer

```sh
omari measurements scan.nii.gz --json
omari measurements study/ --series 1.2.840... --json
```

The viewer saves its rulers, angles, regions and grown volumes (on `Ctrl+S` only), and `measure` adds to them, in a file beside the scan: `<scan>.omari.json` for NIfTI, `series-<hash>.omari.json` in the series' folder for DICOM. `measurements` gives `file`, `exists`, and `measurements`, each with `kind` (`ruler`, `angle`, `region`), `plane`, `slice` (from 1) and `points` (`[column, row]` in the slice's pixels, as `stats` takes them: a ruler's two ends, an angle's end, vertex and end, a region's opposite corners), and its numbers worked out from the scan: `length_mm`, `degrees`, or a region's `count`, `mean`, `sd`, `min`, `max` and `area_mm2` in the first volume. A `volume` (grown in the viewer with `Shift+G`, as `stats --grow` does) has no `points` but its `seed` (x, y, z from 1), `tolerance` and `grown_in_volume`, with `volume_mm3` (or `volume_voxels`), `count`, and `mean`, `sd`, `min` and `max` in the first volume; its `plane` and `slice` are where it was clicked. The file keeps how many voxels it held and their shape when it was saved, and a volume that comes out otherwise when it is grown again doesn't fit the scan: the scan was replaced by another on the same grid, or the file is from an omari that grew differently. `export --annotate` outlines it on every slice it crosses, in any plane. Where the file doesn't say how large a pixel is, `length_mm` and `area_mm2` are null and `length_px` and `area_px2` have them in pixels: never report those as millimeters. Each has its `note` where one was given. `skipped` counts measurements in the file that don't fit the scan, which are left out, with a line on stderr: when it isn't 0, say that the list is not all that was saved. A damaged file, one from a newer omari, or one of a scan with another grid fails. `info --json` has `measurements` with the `file`, its `count`, and `error` (null, or `json`, `grid`, `version`, `too-large`, `unreadable`, `partial`).

## Leave measurements in the viewer

```sh
omari measure scan.nii.gz --grow 73,7,135 --plane coronal --note "Right kidney" --json
omari measure scan.nii.gz --plane coronal --slice 7 --ruler 70,95,82,150 --note "Length"
omari measure scan.nii.gz --slice 40 --center 120,96 --radius 10,6 --note "Cortex"
omari measure scan.nii.gz --remove 2
omari measure scan.nii.gz --clear
```

`measure` adds one measurement to the file beside the scan, the same file the viewer saves with `Ctrl+S`, so it is there when the scan next opens. A viewer that has the scan open shows it at once and goes to it: this is how to show someone what you found. Add them one at a time, in the order they should be walked through (`N` in the viewer goes from one to the next).

`--grow x,y,z` adds a volume, grown as `stats --grow` grows it, with `--tolerance` and `--volume` as there; `--plane` says which plane it is shown on first. `--ruler column,row,column,row` adds a ruler and `--center` with `--radius` an ellipse, on `--plane` and `--slice`, in the slice's pixels as `stats` takes them. `--note` is a few words shown with it, one line of up to 80 characters: say what it is ("Left kidney"), not what it means. The JSON has `file`, `count` (how many the file now holds) and `added`, the measurement with its numbers as `measurements` gives them and its `number` in the list. `--remove` takes one out by that number, and `--clear` all of them, which removes the file.

Try a volume with `stats --grow` first, and add it once its size is believable. Then look at what was added before saying anything about it: `export --annotate` on a few slices through it, in more than one plane, and `render --style see-through --measured`, which draws every saved volume in the highlight color. A region that leaks into what lies beside the thing, or stops short of its edge, is not a measurement of it: take it out with `--remove` and grow it again with another `--tolerance` or from another voxel.

It exits 1 and writes nothing when the file can't be read whole (damaged, from a later omari, of another grid, or holding measurements that don't fit the scan), when the file is a link, or when it is full (2,000 measurements, 64 of them volumes). If the viewer has changes of its own that aren't saved, it keeps them and asks the user before either replaces the other.

## Limits

Omari is for looking, not diagnosis. It doesn't read NIfTI-2, color images, or big-endian, deflated, MPEG and HTJ2K DICOM. Lossy JPEG, JPEG 2000 and JPEG-LS DICOM need `ffmpeg`.

## The window

`omari scan.nii.gz` (or `omari open scan.nii.gz`) opens the viewer, and `omari t1.nii.gz flair.nii.gz` opens it comparing the two; it never returns until closed, so don't run it from an agent's shell.
