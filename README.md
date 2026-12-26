# Cube Timer for 3DS

## Build it
**On GitHub (nothing to install):** put these files in a repository, including `.github/workflows/build.yml`.
(The web uploader can skip hidden folders; if so, use "Add file > Create new file" with that path.)
Open the **Actions** tab, pick the latest run and download `cubetimer`.

**On your computer:** install devkitPro's `3ds-dev` package, then run `make`.

Copy `cubetimer.3dsx` into the `/3ds/` folder on the SD card and open it from the Homebrew Launcher.

## Controls
| Action | Control |
|---|---|
| Start | Hold A (or L+R) until green, release |
| Stop | Any button or touch |
| Inspection (on by default) | Tap A to begin, then hold and release; B cancels |
| +2 / DNF / delete last solve | X / Y / B |
| New scramble | SELECT |
| Change tab | D-pad left/right or touch |
| Quit | START |

## Scrambles
* 3x3, 3x3 OH, 3x3 BLD: random state (two-phase solver)
* 2x2: random state, at least 4 moves from solved
* 4x4 to 7x7, 4x4/5x5 BLD, Pyraminx, Skewb, Square-1, Megaminx, Clock: **random moves**, not competition-grade random state

## Data
Saved to `/3ds/cubetimer/data.txt` after every change, with the previous copy kept as `data.txt.bak`.
"Export CSV" writes `sessionN.csv` to the same folder.

Averages follow the usual rules: drop the best and worst 5% (rounded up), so ao5 and ao12 drop one of each.
