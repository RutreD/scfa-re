# Will this game slow down? The maths of the lobby's forecast

The lobby shows for each player whether the game being set up is likely to run below full speed on their computer, how far below and from which minute (issue [#779](https://github.com/Draiget/scfa-re/issues/779)). The article describes how that is computed, how it was tested and what is still open:

- [English edition (PDF)](SIM_SPEED_FORECAST_EN.pdf)
- [Russian edition (PDF)](SIM_SPEED_FORECAST_RU.pdf)

In short:

- Each computer measures once how long a beat of the simulation takes with a growing number of units. The lobby sends that small curve instead of a single score.
- The forecast compares the setup with 65 recorded games and scales their beat times to each computer. A game slows down when 100 beats in a row take longer than the speed allows.
- The first answer comes from a compact form of those games. Where that form can't decide, the program reads the original beats, so the decision is the same as with the full data. `ui_SimSpeedCompact` in [the switches](../reference/SWITCHES.md) turns the form off.
- Forecasts that would read the running match are described as well. They are experiments and not part of the game. None of them is shown to state its chances within 5 percentage points in every range. A test on matches nobody has read yet is planned in writing and has not been run.

Limits to keep in mind:

- Almost all slowdowns in the study come from recorded games whose beat times were multiplied, because the test computers were too fast to slow down. How often the forecast is wrong on real slow computers is not known yet.
- Only a few computers were measured, two of them servers. Results on other hardware may differ.

## Code and results to download

[simspeed-public-2.0.0.zip](simspeed-public-2.0.0.zip) (2.2 MB) holds the formulas and coefficients of the experimental forecasts, the program that scores them, the summary results behind the article's tables, the written plans of the tests and the article's sources. Its SHA-256:

```
6229c584108429eb8301f738772ff0d8e3ed022887c587637612f4ab974079f0
```

Compare it before you use the archive. After unpacking, `python run/check_all.py` (Python 3.10 or newer with numpy) checks each file, runs the tests and compares the published results with each other in about a minute.

What can be repeated, and what can't:

| With | You can repeat |
|---|---|
| the archive alone | the theorems on random numbers, every forecast and warning rule of a running match for any load and minute, the scoring method on made-up matches, and whether the article's numbers agree with the summary results |
| the archive and this repository | the lobby's forecast, the compact form for the 65 reference games (Tables 6 and 7) and the test with damaged files |
| neither | the scores, calibration and warning rates of the article, the fitting of the coefficients and the timing tables. They need the recorded matches |

The recordings stay private: data about a single match can lead to its players. The archive therefore has no match numbers, no list of maps and no beat times. For the third row readers have the code, the plans and the study's word. `REPRODUCIBILITY.md` in the archive goes through the results one by one.

## The next two tests

Neither has been run, and nothing has been measured for them.

- **E14** scores the forecasts on 700 matches that nobody has read. Two amendments were written before any match was drawn. The first, of 31 December 2026, raises the number from 600, because about a quarter of the recordings can't be used, and says when two forecasts count as equally good. The second, of 1 January 2027, defines when a warning counts as a hit, adds a score in which matches with and without AI weigh the same, and tests the plan against more lost matches.
- **S15** measures a computer that is slow by itself and compares it with multiplied beat times. Its scoring program was fixed before any slow computer was chosen.

[simspeed-protocols-1.0.0.zip](simspeed-protocols-1.0.0.zip) (58 KB) holds both amendments, the protocol of S15 with its own amendment, the programs for the draw, the counting of warnings, the rule for equal forecasts and the report of S15, and their tests. Its SHA-256:

```
0a5312da29b24f633dd1d1a42e4b97ccba6c2d6bb5126de23517c73d407a9773
```

`python run_tests.py` in it runs the tests in a few seconds.

**A correction to archive 2.0.0.** Its programs call a warning false by the time a slowdown is confirmed and a hit by the time it begins, 10 seconds earlier. A warning shown between 9:50 and 10:00 before the beginning is counted as both. On the matches of the article this moves the share warned at least 2 minutes ahead by at most 0.1 points and at least 5 minutes ahead by at most 0.4 points. The false-warning rates don't change. The archive stays as it was published; the new programs count both ways and say which is which.
