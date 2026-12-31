# Omari

![Omari showing a T1 head scan in 3D from behind, cut open through a tumor whose measured volume, about 87.2 cm³, is tinted yellow on the cut faces, with the axial, coronal and sagittal planes beside it and the volume outlined in each](docs/screenshot.png)

A viewer for MRI scans on [Omarchy](https://omarchy.org). It opens a scan and shows it in the axial, coronal and sagittal planes, one at a time or all three together, linked through one point, and in 3D, cut open at that point. You walk through the slices, adjust brightness and contrast, zoom in, and read the value of any voxel, and in a time series how that value changes from one volume to the next. You measure distances, angles, the values inside a region, and the volume of something from a click inside it, and the measurements stay on the scan while you look around. A second scan of the same patient opens beside the first or over it, lined up through where each lies in the patient, and `F` fits it to the first by the pictures when the patient moved between the two. `I` shows what the file says about the scan. There is a key for every tool, and `F1` shows them all. Omari never changes your scans: the only file it writes beside one is its measurements, and only when you press `Ctrl+S` or run its `measure` command.

Omari is for looking at scans, not for diagnosis.

**[See the demo](docs/demo.md)**: every feature, step by step, on real scans.

[![Omari on the Omarchy desktop, showing a head scan in 3D, see-through, with a measured tumor in orange inside it and the three planes beside it](docs/demo/film.png)](https://github.com/yamz8/omari/releases/download/v0.6.2/omari-demo.mp4)

**[Watch the film](https://github.com/yamz8/omari/releases/download/v0.6.2/omari-demo.mp4)** (25 seconds, no sound): a tumor inside the see-through head, the scan cut open in 3D, a ruler across the tumor, a second scan fitted to the first, and the tumor's volume from a search and one click.

## What it does

- **One plane, or all three.** `1`, `2` and `3` show the axial, coronal and sagittal planes, and `V` shows all three at once, the one you are working on large and the other two beside it. In the three, a click or a drag moves a crosshair, and the other two planes cut through the point you picked. `X` hides the crosshair. Three small pictures in the bar show the layouts there are, and a click on one goes to it.
- **The scan in 3D.** `4` shows the surface of the patient, shaded, and cut open at the point the planes share, so that the scan's own values show on the cut faces; `4` again goes back. A drag turns it, the wheel zooms, a double click returns to the view it opened with, and `Space` turns it slowly. `X` closes the cut or opens it, and `Shift+X` makes the surface see-through. The three planes stay beside it, small, and a click or a step through the slices in one of them moves the cut. A measured volume shows in the accent color: tinted on the cut faces, and whole inside the see-through surface.
- **Measurements that stay.** `M` draws a ruler in millimeters, `A` an angle, and `G` an ellipse that gives the mean, standard deviation, range, area and voxel count of what is inside it. Draw as many as you like, on any plane: each stays on its slice, and you can select it, drag its handles, or remove it, and `Ctrl+Z` takes back any change. `Ctrl+S` saves them beside the scan, and they are there again the next time it opens; the window says when some aren't saved, and asks before closing or opening another scan would lose them. `Ctrl+C` copies them all as a table for a spreadsheet.
- **The volume of something, from one click.** With `Shift+G`, click inside a tumor, a cyst or a ventricle: a region grows from the click through the neighboring voxels and slices for as long as each is like the one before, and stops at the thing's edge. Omari gives its volume in cm³, marked ≈ as the estimate it is, with the mean, standard deviation, range and voxel count of what it holds, and outlines it on every slice it crosses, in all three planes. To set by hand how much it takes in, hold the press and drag: the further from the click, the more, up to the most one volume takes, which Omari says when the drag reaches it. Where nothing stands out, Omari says so and adds nothing. It is an estimate to check by eye (see [Limits](#limits)).
- **Measurements from a coding agent.** `omari measure` adds a ruler, a region or a grown volume to the measurements beside a scan from the terminal, with a few words on what it is. A window that has the scan open shows it at once and goes to it, so an agent asked to measure something can show where it measured. `N` and `Shift+N` go from one measurement to the next, each on its own slice, and its note is on its label. The numbers are still worked out from the scan by Omari, never taken from the file. If you have changes of your own that aren't saved, they stay, and saving asks which to keep.
- **A voxel over time.** In a time series, `T` plots the value of the voxel under the pointer across the volumes, as a small curve in the corner of the picture, with its lowest and highest values beside it and a dot at the volume that is showing. A click on the curve goes to the volume there.
- **Two scans compared.** `Shift+O` opens a second scan (a T2 or FLAIR beside a T1, after contrast beside before), and `Shift+S` takes another series of the same study. `D` shows them side by side, the second over the first, or either alone. The overlay is in color or gray, stronger or fainter, and each scan has its own brightness and contrast. The pointer reads both scans' values at once, and a region gives both scans' numbers. `F` fits the second to the first when the patient moved between them.
- **Scan details.** `I` shows what the file says about the patient, the study, the acquisition (sequence, TR, TE, flip angle, field strength and so on), the grid and the scanner.
- **A slice as a picture.** `E` saves the slice as you see it, overlay included, as a PNG with square pixels, and in the 3D view the scan as you have turned it. `Shift+E` saves it to show someone: larger, with its measurements and the letters of the patient's sides drawn on it.
- **In your language.** Omari follows the Omarchy language and theme.

## What it opens

- **NIfTI-1** volumes, `.nii` and `.nii.gz`, in either byte order. A time series or a diffusion set opens with every volume, and `[` and `]` step through them. Omari declines a multi-volume series over 500 million voxels in total, or a file with more than one element on any axis beyond the fourth.
- **DICOM** series, 8 or 16 bits: uncompressed, RLE and lossless JPEG by itself, and lossy JPEG, JPEG 2000 and JPEG-LS through `ffmpeg`. Open any file of a series and Omari gathers the rest from the same folder; open or drop a folder and it shows the largest series inside. `S` lists every series it found, to open another. A time series (a functional run, a diffusion set, several echoes) opens with all its volumes; one stopped partway opens with its whole volumes, and the details say how many images were left out. Enhanced multi-frame files are taken apart frame by frame, each placed and scaled as the file says. A series that doesn't fit one grid is listed in parts, each a series of its own: magnitude and phase, the planes of a localizer, slabs tilted differently or set apart, the slices on either side of a missing one. A copy of an image under another name is taken once.

Scans are turned to the patient using the orientation in the file, and shown in radiological convention: the patient's right is on the left of the screen, and the letters at the edges say which side is which.

Values are the file's own: an image stored with its lowest value white (`MONOCHROME1`) is only shown that way round, and `R` and `W` go between the brightness and contrast that show most of the scan and the ones the file asks for. Where a file doesn't say how large its voxels are, the window says so, and lengths and areas are in pixels rather than a guess at millimeters.

A second scan is put on the first one's grid through where both lie in the patient, oblique scans included, so a slice and a voxel are the same place in both. Scans that don't say where they lie are lined up by their centers, and the window says so, since the centers may not be the same place. Scans that don't overlap at all aren't compared.

If the patient moved between the two scans, `F` fits the second to the first by the pictures: it finds the turn and shift (three of each) that lay it best on the first, judged by how well the values of one predict the values of the other (normalized mutual information), so a T2, a FLAIR or a functional run fits a T1. It starts from where the files place the second, takes a second or two, and never runs by itself. The corner then says the second was fitted and how far it moved, in millimeters and degrees, and regions measured in it are measured again where it now lies. `F` again shows it where the files place it, and back. When no fit is clearly better than that placement, when too little of the two overlaps, or when the best fit is at the edge of what it searches (50 mm and 30°), Omari says it couldn't fit them and leaves the second where it was.

Color images, NIfTI-2, big-endian and deflated DICOM, and MPEG or HTJ2K aren't read, nor is a DICOM series whose slices can't be cut into evenly spaced stacks, or that has more images at some positions than at others beyond a last volume left unfinished. Omari says so in the window.

## Shortcuts

`F1` shows them all in the window. Type to search, then press `Return` to run the chosen action. If a row lists several keys, type the exact shortcut to pick one. For example, `End` goes to the last slice and `Shift+E` saves an annotated picture.

**Scan**

| Key | Action |
| --- | --- |
| `O` | Open a scan |
| `S` | Choose another series |
| `I` | Scan details |
| `E` `Shift+E` | Save the slice as a picture, plain or with its measurements; in 3D, `E` saves the 3D picture |

**Planes and slices**

| Key | Action |
| --- | --- |
| `1` `2` `3` | Axial, coronal, sagittal |
| `Tab` | Next plane |
| `V` | One plane, or all three |
| `4` | The scan in 3D, and back |
| `X` | Hide or show the crosshair (in the three planes) |
| `X` `Shift+X` | Cut open or whole, solid or see-through (in 3D) |
| `↑` `↓` | Next or previous slice (also `K`, `J`, and the wheel) |
| `PgUp` `PgDn` | Ten slices at a time |
| `Home` `End` | First or last slice |
| `[` `]` | Previous or next volume |
| `T` | Plot a voxel across the volumes (in a time series) |
| `Space` | Play through the slices, or pause (in 3D, turn the scan slowly, or pause) |

**Compare**

| Key | Action |
| --- | --- |
| `Shift+O` | Open a second scan to compare |
| `Shift+S` | Compare with another series of the study |
| `D` | Side by side, overlaid, or either scan alone (no side by side in the three planes) |
| `,` `.` | Fainter or stronger overlay |
| `Shift+H` | Overlay in color or in gray |
| `Alt+B` `Alt+C` `Alt+R` `Alt+W` | Brightness and contrast of the second scan (with `Shift` for darker and less) |
| `F` | Fit the second scan to the first by the pictures, or place it by position |
| `Shift+D` | Close the second scan |

**Picture**

| Key | Action |
| --- | --- |
| `B` `Shift+B` | Brighter or darker |
| `C` `Shift+C` | More or less contrast |
| Drag (`Shift`+drag in the three planes and in 3D) | Brightness up and down, contrast sideways |
| `R` `W` | Reset brightness and contrast, or take the file's own (again for the next, when it has several) |
| `+` `-` `0` | Zoom in, zoom out, fit (or `Ctrl` and the wheel); in 3D, zoom in, zoom out, the opening view (or the wheel, and a double click) |
| `Shift+←↑↓→` | Move a zoomed slice (or drag with the right button); in 3D, turn the scan (or drag) |

**Measure**

| Key | Action |
| --- | --- |
| `M` | Measure a distance with a ruler (`Esc` to stop) |
| `A` | Measure an angle: drag one arm, then click the other |
| `G` | Measure the values in an ellipse (`Shift` for a circle) |
| `Shift+G` | Measure the volume of what you click |
| `N` `Shift+N` | Go to the next or previous measurement |
| `Del` `Shift+Del` | Remove the selected measurement, or all of them |
| `Ctrl+Z` `Ctrl+Shift+Z` | Undo or redo a change to the measurements |
| `Ctrl+C` | Copy the measurements as a table |
| `Ctrl+S` | Save the measurements beside the scan |

**App**

| Key | Action |
| --- | --- |
| `F1` | Show or hide the shortcuts |
| `Q` | Quit (asking first when measurements aren't saved) |

Moving the pointer over the slice shows the voxel under it and its value, and with a second scan open, the second's value there too.

With a tool on, a click on a measurement's label or handle selects it, and dragging a handle adjusts it. With the volume tool, a click inside a volume that is already measured selects it. A region's numbers are of the volume of a time series that is showing, and a volume is grown in the one that was showing when you clicked.

## Limits

- A measurement file can hold up to 2,000 measurements, including up to 64 grown volumes. If a save would leave out any measurements on reopening, Omari keeps the previous file and leaves your edits unsaved.
- Picture exports use the view you chose when you pressed `E` or `Shift+E`, even during playback. Choose a name ending in `.png`. Omari can replace a PNG or an empty file, and refuses to save pictures or measurements through symbolic links.
- Measurements are saved as geometry, in a file beside the scan: `head.nii.gz.omari.json` beside `head.nii.gz`, and for a DICOM series a `series-<hash>.omari.json` in its folder, one per series. Their numbers are worked out again from the scan each time it opens. A file that doesn't fit the scan (another grid, damaged, or from a newer Omari) isn't shown, and is only replaced when you say so. Nothing about the patient goes in it. A volume is saved as the voxel it grew from and how strong an edge it stops at, with how many voxels it held and their shape, and is grown again from the scan. One that comes out as another region than was saved, because the scan was replaced by another on the same grid or the file is from an Omari that grew differently, is not shown with a new number: it counts as a measurement that doesn't fit the scan. A file with a volume in it isn't read by an Omari from before there were volumes. A measurement can carry a note of up to 80 characters on one line, which `omari measure` gives it; it is the one thing in the file that isn't geometry, and says whatever its writer put there. A file with a note in it isn't read by an Omari from before there were notes.
- Regions are ellipses (or circles), or volumes grown from a click; there is no freehand outline.
- A measured volume is an estimate, not a segmentation. The region grows from the click for as long as the step from one voxel's value to the next, in the scan lightly smoothed, stays under a threshold, and Omari picks the threshold at which the region holds its size longest before it breaks out into what lies around it. That rule was tuned on few scans. It follows edges in the values of one scan, which is not always where the thing ends: where a tumor shades into the tissue beside it the region stops short or leaks, and a little more threshold can take in far more (the demo's tumor is 87 cm³ at the 2.6 Omari picks, 85 cm³ at 2, and 630 cm³ of brain at 3). Look at its outline in all three planes before using the number. A voxel on the thing's edge holds part of it, and counts whole when its value is nearer the thing's than what lies beyond: over an edge that evens out, to within a tenth or so for something a few voxels across and closer for something larger, in a clean scan and a noisy one alike (the tests hold balls of 4 to 10 voxels' radius to 8%). What the region wholly encloses, a vessel or a speck, counts as part of it. A region holds no more than a third of the scan or 1.5 million voxels, before its edge voxels and what it encloses are counted in: a drag or a `--tolerance` that would take in more gets the largest region short of that, and is told so. That may be the thing alone, where the next step would run on through what surrounds it, or far more than the thing. Where nothing stands out (air, white matter that runs on without an edge) it measures nothing until you drag, and where the click lies in one value that runs on through the scan, as the zero around a skull-stripped brain, nothing at all, which it says.
- The 3D view shows the first scan only, even with a second one open, and of a time series the volume that is showing. It shows a surface, the edge of the patient against the air, found from the scan's own values and smoothed; nothing of the inside shows except on the cut faces and as measured volumes. So it suits a head or a body with air around it; a scan with fewer than 8 voxels along an axis, or with nothing to tell from air, isn't drawn, and the window says so. It is drawn on the processor, not the graphics card: coarsely while it turns, finely once it rests. Seen from the front the patient's left is on the right of the picture, as when standing before them, which is the other way round from the planes; the small letters in its corner say which way the patient's sides run. A scan that doesn't say how it lies is drawn along its own axes, without those letters, and its sides may be swapped.
- The curve of a voxel across the volumes is of the first scan. It is as tall as that voxel's own range, so a change of a few units looks as large as a change of hundreds: read the lowest and highest values written beside it.
- A second scan that is a time series is compared by its first volume.
- Scans are lined up through where their files say they lie until `F` fits them. The fit is rigid: it moves the second as one piece, so it takes the head to have moved without changing shape. It doesn't follow a brain that changed (swelling, surgery, a growing tumor), the jaw and neck moving apart from the skull, or the stretching that functional and diffusion scans carry along one direction; there it finds the best compromise, which can still be millimeters off in places. On synthetic heads it lands within 1 mm (0.1 to 0.7 mm); look at the overlay to check it before reading anything into the pair.
- Most of the window's text in the 49 languages other than English is machine translated, and nobody who reads scans in them has checked it yet. Corrections are welcome: each language is one file in `src/i18n`.

## From the terminal

`omari scan.nii.gz` or `omari path/to/study/` opens the viewer on a scan, and `omari first second` opens it comparing the two.

These commands need no display, take `--json`, and exit 0 or 1 with the reason on stderr:

```sh
omari info study/                     # size, voxels, values, where it lies, details, every series
omari export study/ slice.png --plane sagittal --slice 40
omari export scan.nii.gz measured.png --slice 98 --annotate
omari export t1.nii.gz overlay.png --overlay flair.nii.gz --opacity 40
omari render scan.nii.gz head.png --azimuth 235 --elevation 32 --point 63,166,180
omari stats scan.nii.gz --slice 98 --center 61,168 --radius 19,23
omari stats scan.nii.gz --grow 63,166,197   # the volume of what is around a voxel
omari stats run.nii.gz --voxel 36,68,18     # one voxel's value in every volume
omari measurements scan.nii.gz        # the measurements saved beside it, with their numbers
omari measure scan.nii.gz --grow 73,7,135 --note "Right kidney"   # add one, where the window shows it
omari register t1.nii.gz flair.nii.gz # fit the second to the first by the pictures
omari skill install                   # teach your coding agents to use them
```

`omari skill` prints the bundled instructions. `omari skill install` writes them to `~/.agents/skills/omari/SKILL.md` and links that folder under `~/.claude/skills` if you use Claude Code. You can share the whole skills folder or link the Omari folder to an existing directory. The installer leaves a symlinked `SKILL.md` or a conflicting Claude Code entry alone. With `--json`, it reports the `file` path and the `link` path, or `null` when there is no Claude Code folder.

`info` gives where the first voxel lies in the patient and what the file says about the scan, the same details as `I`. `export --annotate` draws the measurements saved beside the scan on the slice, as `Shift+E` does. `export --overlay` draws a second scan over the slice in color, lined up as in the window, and `--register` fits it first, as `F` does. `register` gives the fit: the shift in millimeters and the turn in degrees, as a matrix too, and how alike the two are before and after; it exits 1 when it can't fit them. `render` saves a picture of the scan in 3D, as `4` shows it: seen from `--azimuth` degrees around the patient (0 in front, 90 at the patient's left, 180 behind) and `--elevation` degrees above, cut open at `--point`, or with `--style` `whole`, `see-through` or `cut-see-through`. `--mark` draws the voxels above zero of a second scan, such as a segmentation, in a highlight color, and `--measured` the volumes saved beside the scan. `stats` measures the voxels inside an ellipse on a slice, given in the slice's pixels. With `--grow x,y,z` it measures a volume instead, grown from that voxel as `Shift+G` grows it from a click, at the threshold it works out or the one `--tolerance` gives, and exits 1 when nothing stands out there. With `--voxel x,y,z` it gives one voxel's value in every volume of a time series, which is what `T` plots. Both take the voxel as the window names the one under the pointer, counted from 1. `measurements` lists what was saved with `Ctrl+S`, its numbers worked out from the scan, and `info` says how many there are. `measure` adds to them: `--grow x,y,z` a volume, `--ruler column,row,column,row` a ruler, `--center` and `--radius` an ellipse, each with a `--note` of a few words; `--remove` takes one out by its number in that list and `--clear` all of them. It is the one command that writes beside a scan, and it leaves a file it can't read whole as it is. `render --measured` draws the saved volumes in the 3D picture. `omari <command> --help` lists every option.

## Building

```sh
bin/build                                # cmake into build/
bin/test                                 # builds, then runs the tests offscreen
cmake --install build --prefix ~/.local  # puts it in the app launcher, and offers it for .nii and DICOM files
```

It needs `cmake`, a C++ compiler, `qt6-base`, `qt6-declarative`, `qt6-svg`, `qt6-wayland`, `zlib`, and `ffmpeg` (for compressed DICOM, and for the tests), all part of Omarchy. The tests also need `ttf-liberation`, the font they lay the window out in, and `noto-fonts` for its Arabic.

## License

MIT. The portal file picker is adapted from [Omacut](https://github.com/omacom/omacut).
