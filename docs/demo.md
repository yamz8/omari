# Omari, start to finish

A walk through everything Omari does, on real scans. Every picture here is the real window, driven by `tools/demo.cpp`.

![Omari walking through a head scan, changing planes, zooming, measuring, stepping through a time series, showing a tumor in three planes with regions measured, and comparing two scans](demo/demo.gif)

The scans are public. The T1 head series and the functional run are the [datalad example DICOMs](https://github.com/datalad/example-dicom-structural) (public domain, PDDL), two scans from the studyforrest project, both of participant 02 as their files say; the two single images in the study are test files from [pydicom](https://github.com/pydicom/pydicom-data). The scan with a tumor is patient 3 of [BTC_preop](https://openneuro.org/datasets/ds001226) on OpenNeuro (Aerts and Marinazzo, CC0), a T1 NIfTI with the scanner's note cleared from its header.

## The film

[![Omari with two regions and a ruler drawn on a head scan with a tumor](demo/film.png)](https://github.com/yamz8/omari/releases/download/v0.5.1/omari-demo.mp4)

**[A one-minute film](https://github.com/yamz8/omari/releases/download/v0.5.1/omari-demo.mp4)** of the real window, driven by `tools/film.cpp`, with no sound. It uses the scan with a tumor below and a diffusion scan of the same patient, from the same data set. This is a demonstration, not a reading.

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

The corner says what is open, with its brightness and contrast under the name; the bar below has the planes, a slider through the slices, and which slice is showing. The scan's size and the size of a voxel are in its details ([step 12](#12-scan-details)). The letters at the edges say which side of the patient is where: **R**ight and **L**eft, **A**nterior and **P**osterior, **S**uperior and **I**nferior. The patient's right is on the left of the screen, as in radiology.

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

`B` brightens and `Shift+B` darkens; `C` adds contrast and `Shift+C` takes it away. With the mouse, drag up and down for brightness and sideways for contrast. `R` puts both back, and `W` takes the brightness and contrast the file asks for, when it has its own.

![The same slice with more brightness and contrast](demo/05-window.png)

The corner shows the numbers radiologists use for this, under the scan's name: the **window** (how wide a range of values is spread from black to white) and the **level** (the middle of that range).

## 5. Zoom in, and read a voxel

`+` and `-` zoom, and `0` fits the slice to the window again; `Ctrl` and the wheel zoom at the pointer. Move a zoomed slice with `Shift` and the arrows, or by dragging with the right button.

![Zoomed in on the middle of the brain](demo/06-zoom.png)

While the slice is zoomed, the corner says by how much. Wherever the pointer is, the foot of the picture shows the voxel under it (its place along x, y and z) and its value.

## 6. Measure

`M` turns measuring on. Drag from one point to another, and the ruler says how far apart they are in millimeters, in the patient, not on the screen. The ruler stays with its slice: walk away and come back, and it is still there. `Esc` leaves measuring and the ruler stays; `Del` removes it. Angles and regions come in [step 11](#11-measure-regions-and-angles).

![A ruler across the head, reading 148.8 mm](demo/07-measure.png)

## 7. Save a slice

`E` saves the slice as you see it, as a PNG. The dialog offers a name made of the scan, the plane and the slice (`study-sagittal-138.png`), and the window says when it is saved.

![The window saying the slice was saved](demo/08-saved.png)

The picture has square pixels, so it has the patient's proportions even when the voxels aren't cubes:

![The saved slice](demo/exported-slice.png)

`Shift+E` saves it to show someone: larger, with its measurements and the letters of the patient's sides drawn on it. This is the tumor of [step 11](#11-measure-regions-and-angles):

![A saved slice with two regions, their numbers, and the letters of the patient's sides](demo/annotated.png)

## 8. Choose another series

A study usually holds several series. When Omari finds more than one, the corner says so, and `S` lists them: arrows to move, `Return` to open.

![The list of the study's three series](demo/09-series.png)

## 9. Step through a time series

A functional run or a diffusion set is many volumes of the same place. Omari keeps them all: `[` and `]` step back and forth, and the corner says which one is showing. This run has 156 volumes of 35 slices, from 5,460 DICOM files.

![A functional run, volume 1 of 156](demo/10-volumes.png)

## 10. All three planes at once

`V` shows the axial, coronal and sagittal planes together: the one you are working on large, and the other two small beside it. They are linked through one point: click or drag in any of them, and the other two cut through the place you picked, where a crosshair marks it. Here a drag on the axial plane and one on the coronal put the point in the middle of a meningioma, and all three planes show it.

![The three planes of a head scan, the crosshair through a tumor in each](demo/11-planes.png)

The large plane is the one the keys act on. `1`, `2`, `3` and `Tab`, the plane buttons in the bar, or a click on a small plane's name make another one large; pointing in a small plane only moves the point. `X` hides the crosshair and shows it again, `Shift` and a drag change brightness and contrast here, and `V` goes back to one plane.

## 11. Measure regions and angles

`G` measures the values inside an ellipse: drag across it, holding `Shift` for a circle. Its label gives the mean and the standard deviation of the voxels inside, its area and how many voxels it holds, and the corner adds their range. Here one region lies inside the tumor and the other in the white matter across the midline from it, on the same slice:

![Two regions on an axial slice: in the tumor, mean 197 and SD 12.3 over 13.8 cm²; in the white matter, mean 281 and SD 8.29 over 1.4 cm²](demo/12-regions.png)

The tumor reads a mean of 197 (SD 12.3, over 1,376 voxels), darker than the white matter's 281 (SD 8.29, over 146 voxels), and about as even. These are the scanner's own units, which only compare within one scan.

Measurements are kept together, on whichever planes they were drawn: here a ruler across the tumor in the coronal plane reads 52.1 mm, and an angle over it in the sagittal plane (`A`: drag one arm to the vertex, then click where the other ends) reads 56.3°. In the three planes each shows on its own plane, and the corner adds what the label of the selected one leaves out. The crosshair is hidden here with `X`, so that it doesn't run along the ruler.

![The three planes through the tumor: the two regions on the axial plane, the ruler on the coronal and the angle on the sagittal](demo/13-together.png)

With a tool on, a click on a measurement's label or handle selects it, and its handles can be dragged. `Del` removes the selected one and `Shift+Del` all of them, `Ctrl+Z` takes back any change and `Ctrl+Shift+Z` makes it again. `Ctrl+S` saves them in a file beside the scan, so that they are there again when it next opens, and `Ctrl+C` copies them as a table, ready to paste into a spreadsheet:

| Kind | Plane | Slice | Volume | Length (mm) | Angle (°) | Mean | SD | Min | Max | Area (mm²) | Voxels |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| region | axial | 198 | 1 | | | 197.3895349 | 12.30530438 | 149 | 232 | 1378.44 | 1376 |
| region | axial | 198 | 1 | | | 280.8767123 | 8.287831055 | 262 | 310 | 142.37 | 146 |
| ruler | coronal | 169 | | 52.13 | | | | | | | |
| angle | sagittal | 61 | | | 56.35 | | | | | | |

## 12. Scan details

`I` shows what the file says about the scan: for a DICOM series the patient, the study, the acquisition (sequence, repetition and echo times, flip angle, field strength and more) and the scanner; for any scan its size, voxels, field of view, values and where its first voxel lies in the patient. A NIfTI file says little, and this one says only how its values are stored and what its coordinates are relative to. `I` or `Esc` closes it.

![The scan details of the NIfTI scan: file, size, voxel size, field of view, values, where the first voxel lies, how it is stored](demo/14-details.png)

## 13. Compare two scans

`Shift+O` opens a second scan to compare with the first, and `Shift+S` picks one from the first's own study; from a terminal, `omari first second` opens both. The second is put on the first one's grid through where each lies in the patient, so the same slice and the same voxel are the same place in both. Here the T1 is compared with the functional run of the same participant, from another session, with voxels over four times as wide and slices five times as thick:

![The T1 and the functional run side by side on the same axial slice through the ventricles, a ring in the second marking where the pointer is in the first](demo/15-side-by-side.png)

Side by side, the two panes zoom and move together, a ring marks in each where the pointer is in the other, and the foot of the picture gives both scans' values under it. `D` goes on to the second over the first, then to either alone. In the three planes the pair shows overlaid:

![The functional run over the T1 in color, in all three planes](demo/16-overlay.png)

`,` and `.` make the overlay fainter or stronger (40% here), and `Shift+H` turns it from color to gray. `Alt+B`, `Alt+C`, `Alt+R` and `Alt+W` (with `Shift` for darker and less) change the second scan's brightness and contrast alone; here it was darkened a little, so that its values spread from red to yellow rather than all showing yellow. A region measured with two scans open gives both scans' numbers. `Shift+D` closes the second.

Scans that don't say where they lie are lined up by their centers, and the corner says so, since the centers may not be the same place. Of a time series, the second scan's first volume is compared. If the patient moved between the two, `F` fits the second to the first by the pictures, and `F` again puts it back.

## 14. The shortcuts

`?` shows every key, grouped by what it acts on. So does a click on **Shortcuts**, at the end of the bar. Type to search them: only the rows that match stay, the arrows move through them, and `Return` does what the chosen row says.

![The shortcuts overlay, in six groups](demo/17-shortcuts.png)

`Q` quits.

## From the terminal

These commands need no window at all, for scripts and coding agents. They take `--json`, and exit 1 with the reason on stderr when something can't be done.

`omari info` describes a scan and the series beside it: its size, values, how it is turned, where its first voxel lies in the patient, and then what the file says about the patient, the study, the acquisition and the scanner, as `key: value` lines (cut off here):

```console
$ omari info study/ | head -8
anat-T1w
274 x 384 x 384 voxels of 0.699988 x 0.666667 x 0.666667 mm
Values 0 to 271
Turned to the patient: x to the left, y to the back, z to the head
Voxel 0,0,0 at -91.4496, -160.06, -142.505 mm
  series 1  -  1 images  1024 x 1024  1.3.6.1.4.1.5962.1.3.5.1.20040826185059.5457
  series 18  marked lesion<MPR Collection>  1 images  484 x 484  1.3.12.2.1107.5.2.30.25641.30010005113009191059300000190
* series 401  anat-T1w  384 images  274 x 384  1.2.826.0.1.3680043.2.1143.515404396022363061013111326823367652
$ omari info tumor.nii.gz
160 x 256 x 256 voxels of 1 x 1 x 1 mm
Values 0 to 1076
Turned to the patient: x to the left, y to the back, z to the head
Voxel 0,0,0 at -74.9216, -147.823, -135.547 mm
data-type: int16
space: scanner
```

`omari export` saves any slice as a PNG:

```console
$ omari export study/ coronal.png --plane coronal --slice 200
Wrote coronal.png: coronal slice 200 of 384, 288 x 384
```

![The coronal slice that command wrote](demo/cli-coronal.png)

`--series <id>` picks another series, `--volume` a volume of a time series, and `--window` and `--level` set the range of values shown. `--overlay` draws a second scan over the slice in color, lined up as the window lines it up, and `--opacity` says how strongly (`run/` is the functional run):

```console
$ omari export study/ overlay.png --slice 270 --overlay run/ --opacity 40
Wrote overlay.png: axial slice 270 of 384, 288 x 384
```

![The functional run over the T1, written by that command](demo/cli-overlay.png)

`omari stats` measures the voxels inside an ellipse on a slice, as `G` does. Its centre and radii are in the slice's pixels as `export` lays them out, one per voxel. These are the two regions of step 11 drawn again from the terminal, by their boxes, which the mouse placed a little differently:

```console
$ omari stats tumor.nii.gz --slice 198 --center 61,168 --radius 19,23
1372 voxels on axial slice 198, 1372.88 mm2
Mean 197.318, sd 12.2883, min 149, max 232
$ omari stats tumor.nii.gz --slice 198 --center 98,156 --radius 5,9
144 voxels on axial slice 198, 141.372 mm2
Mean 280.854, sd 8.30786, min 262, max 310
```

`--annotate` makes `export` draw the measurements saved beside the scan, as `Shift+E` does. `omari measurements` lists them with their numbers, and `omari register` fits one scan to another, as `F` does.

`omari skill install` teaches your coding agents these commands.

## What it reads

| | |
| --- | --- |
| NIfTI-1 | `.nii`, `.nii.gz`, either byte order, every volume of a 4D file |
| DICOM, uncompressed | implicit and explicit little endian, 8 and 16 bits, single images, series, multi-frame files, time series |
| DICOM, compressed | lossless JPEG and RLE by itself; lossy JPEG, JPEG 2000 and JPEG-LS through `ffmpeg` |

Not read, and said so in the window: NIfTI-2, color images, big-endian and deflated DICOM, MPEG and HTJ2K.

Omari is for looking at scans, not for diagnosis.
