# Omari, start to finish

A walk through everything Omari does, on real scans. Every picture here is the real window, driven by `tools/demo.cpp`.

![Omari walking through a head scan, changing planes, zooming, measuring, and stepping through a time series](demo/demo.gif)

The scans are public: the T1 head series and the functional run are the [datalad example DICOMs](https://github.com/datalad/example-dicom-structural) (public domain, PDDL), and the two single images in the study are test files from [pydicom](https://github.com/pydicom/pydicom-data).

## On the desktop

[![Omari on the Omarchy desktop, with a ruler across a brain tumor reading 46.9 mm](demo/desktop.png)](https://github.com/yamz8/omari/releases/download/v0.2.1/omari-tumor-demo.mp4)

**[A one-minute recording](https://github.com/yamz8/omari/releases/download/v0.2.1/omari-tumor-demo.mp4)** of the whole desktop: Omari opens a head scan with a meningioma, scrolls to it, compares its values with the tissue around it, zooms in, and measures it in all three planes. The scan is patient 3 of [BTC_preop](https://openneuro.org/datasets/ds001226) on OpenNeuro (Aerts and Marinazzo, CC0), with the scanner's note cleared from its header. The rulers were placed by eye; this is a demonstration, not a reading.

## 1. Open a scan

Start Omari from the launcher, or from a terminal with a scan to open:

```sh
omari path/to/study/
omari scan.nii.gz
```

![The empty window, asking for a scan](demo/01-empty.png)

Press `O` (or `Space`) for the open dialog, or drop a file or folder on the window. You can pick:

- a NIfTI file, `.nii` or `.nii.gz`;
- any one DICOM file: Omari gathers the rest of its series from the same folder;
- a folder: Omari looks through it and its subfolders and opens the largest series.

![An axial slice of a T1 head scan](demo/02-axial.png)

The corner says what is open: the series name, its size in voxels, and the size of a voxel. The letters at the edges say which side of the patient is where: **R**ight and **L**eft, **A**nterior and **P**osterior, **S**uperior and **I**nferior. The patient's right is on the left of the screen, as in radiology.

## 2. Move through it

| Key | |
| --- | --- |
| `↑` `↓`, or `K` `J`, or the wheel | One slice |
| `PgUp` `PgDn` | Ten slices |
| `Home` `End` | The first or last slice |
| `Space` | Play through the slices like a film; again to pause |

The slider at the bottom shows where you are, and can be dragged.

## 3. Change plane

`1`, `2` and `3` show the axial, coronal and sagittal planes; `Tab` goes to the next. Whatever way the scan was acquired, all three are there, and each remembers its own slice.

![The coronal plane](demo/03-coronal.png)
![The sagittal plane](demo/04-sagittal.png)

## 4. Brightness and contrast

`B` brightens and `Shift+B` darkens; `C` adds contrast and `Shift+C` takes it away. With the mouse, drag up and down for brightness and sideways for contrast. `R` puts both back.

![The same slice with more brightness and contrast](demo/05-window.png)

The other corner shows the numbers radiologists use for this: the **window** (how wide a range of values is spread from black to white) and the **level** (the middle of that range).

## 5. Zoom in, and read a voxel

`+` and `-` zoom, and `0` fits the slice to the window again; `Ctrl` and the wheel zoom at the pointer. Move a zoomed slice with `Shift` and the arrows, or by dragging with the right button.

![Zoomed in on the middle of the brain](demo/06-zoom.png)

Wherever the pointer is, the corner shows the voxel under it (its place along x, y and z) and its value.

## 6. Measure

`M` turns measuring on. Drag from one point to another, and the ruler says how far apart they are in millimeters, in the patient, not on the screen. The ruler stays with its slice: walk away and come back, and it is still there. `Esc` puts it away, and `Esc` again leaves measuring.

![A ruler across the head, reading 148.8 mm](demo/07-measure.png)

## 7. Save a slice

`E` saves the slice as you see it, as a PNG. The dialog offers a name made of the scan, the plane and the slice (`study-sagittal-138.png`), and the window says when it is saved.

![The window saying the slice was saved](demo/08-saved.png)

The picture has square pixels, so it has the patient's proportions even when the voxels aren't cubes:

![The saved slice](demo/exported-slice.png)

## 8. Choose another series

A study usually holds several series. When Omari finds more than one, the corner says so, and `S` lists them: arrows to move, `Return` to open.

![The list of the study's three series](demo/09-series.png)

## 9. Step through a time series

A functional run or a diffusion set is many volumes of the same place. Omari keeps them all: `[` and `]` step back and forth, and the corner says which one is showing. This run has 156 volumes of 35 slices, from 5,460 DICOM files.

![A functional run, volume 1 of 156](demo/10-volumes.png)

## 10. The shortcuts

`?` shows every key.

![The shortcuts overlay](demo/11-shortcuts.png)

`Q` quits.

## From the terminal

Two commands need no window at all, for scripts and coding agents. Both take `--json`, and exit 1 with the reason on stderr when something can't be done.

`omari info` describes a scan and the series beside it:

```console
$ omari info study/
anat-T1w
274 x 384 x 384 voxels of 0.699988 x 0.666667 x 0.666667 mm
Values 0 to 271
Turned to the patient: x to the left, y to the back, z to the head
  series 1  -  1 images  1024 x 1024  1.3.6.1.4.1.5962.1.3.5.1.20040826185059.5457
  series 18  marked lesion<MPR Collection>  1 images  484 x 484  1.3.12.2.1107.5.2.30.25641.30010005113009191059300000190
* series 401  anat-T1w  384 images  274 x 384  1.2.826.0.1.3680043.2.1143.515404396022363061013111326823367652
```

`omari export` saves any slice as a PNG:

```console
$ omari export study/ coronal.png --plane coronal --slice 200
Wrote coronal.png: coronal slice 200 of 384, 288 x 384
```

![The coronal slice that command wrote](demo/cli-coronal.png)

`--series <id>` picks another series, `--volume` a volume of a time series, and `--window` and `--level` set the range of values shown. `omari skill install` teaches your coding agents these commands.

## What it reads

| | |
| --- | --- |
| NIfTI-1 | `.nii`, `.nii.gz`, either byte order, every volume of a 4D file |
| DICOM, uncompressed | implicit and explicit little endian, 8 and 16 bits, single images, series, multi-frame files, time series |
| DICOM, compressed | lossless JPEG and RLE by itself; lossy JPEG, JPEG 2000 and JPEG-LS through `ffmpeg` |

Not read, and said so in the window: NIfTI-2, color images, big-endian and deflated DICOM, MPEG and HTJ2K.

Omari is for looking at scans, not for diagnosis.
