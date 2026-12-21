# MixPilot – mix & master assistant for FL Studio (VST3)

MixPilot listens to your whole FL Studio project. It finds tracks that fight over the same frequencies, tracks that are too loud or too quiet for the genre, useless low end and stereo/phase problems. It tells you what to change in plain English, or it can make the changes itself. On the master it adds a genre-aware mastering chain (tonal EQ, glue compressor, mono bass, look-ahead limiter to a LUFS target).

## Where it goes (one plugin, two roles)

| Where | Role | What it does |
|---|---|---|
| **Last slot of each mixer insert** you want analysed (kick, 808, vocal, etc.) | `Track` | Measures that track and applies the fixes the master sends it (level, high-pass, up to 3 EQ cuts, mono low end). Set the **Track type** so MixPilot knows what it's hearing. |
| **Last slot of the Master track** | `Master` | Collects everything, compares it with the genre, writes the report, sends fixes to the tracks and runs the mastering chain. |

All the instances find each other automatically, so no routing is needed. A single plugin can't hear other mixer tracks in FL Studio, which is why each track gets its own lightweight instance. iZotope Neutron/Ozone and Sonible's smart plugins work the same way.

Tips:
- Put the Track instance in the **last** slot so it hears the track the way it reaches the master.
- Don't put MixPilot on both a bus (e.g. a Drums bus) **and** the tracks that feed it, or those sounds get counted twice. Choose one or the other.
- Leave FL's wrapper setting **"Make bridged"** off, or the instances can't talk to each other.
- If an insert uses *Smart disable*, it only gets analysed while it's actually playing (that's fine).

## Workflow

1. Add MixPilot to your inserts (Role = Track) and set each **Track type**. The name comes from FL's insert name, and you can override it.
2. On the Master instance, pick the **Genre**.
3. Press **Listen**, then play the song in FL. The whole song is best, or at least the busiest section.
4. Press **Stop & analyse**. You'll get a report like:
   `"Insert 4" (Pad / Atmos): cut 2.1 dB around 113 Hz (Q 2.2) - it fights with "Insert 1" (Kick) between 89 Hz and 141 Hz.`
5. Either make the changes yourself (the report names FL's stock plugins), or press **Apply fixes**. Each track gets its fix and the mastering chain switches on.
   - **Fix amount** scales every fix (0–100 %).
   - Each track has an on/off switch for its fixes, so you can A/B.
   - **Clear fixes** resets everything.
6. Press Listen once more with Mastering on. MixPilot then fine-tunes the master gain so the output reaches the genre's loudness target.

Fixes are saved with your FL project.

## Genres
Pop, Rock, Metal, Hip-Hop / Trap, Heavy Techno, House / EDM, Lo-fi / Chill, Acoustic / Jazz. Each genre sets:
- a loudness target (LUFS)
- a tonal-balance curve
- the expected level of each track type relative to the mix
- who wins frequency fights (e.g. in trap the 808 owns the sub, in techno the kick does)
- compressor feel
- the mono-bass frequency

The genre data is all in `Source/Genres.h`. The values are sensible starting points, not laws, so edit them to taste or add your own genres.

## Building the plugin

### Easiest: let GitHub build it
1. Create a GitHub repository and upload this folder (keep the `.github` folder).
2. Open the **Actions** tab. The *Build MixPilot* workflow runs automatically.
3. When it finishes, download **MixPilot-VST3-Windows** from the run's *Artifacts*. For the Mac version, start a build by hand first: **Actions → Build MixPilot → Run workflow**.
4. Unzip it and copy `MixPilot.vst3` to:
   - Windows: `C:\Program Files\Common Files\VST3\`
   - macOS: `~/Library/Audio/Plug-Ins/VST3/`. The build is unsigned, so run `xattr -cr ~/Library/Audio/Plug-Ins/VST3/MixPilot.vst3` once.
5. In FL Studio, open **Options → Manage plugins → Find plugins**. MixPilot then shows up as an effect.

### Build it yourself
You need CMake ≥ 3.22, Git, and Visual Studio 2022 with the C++ workload (Windows) or Xcode (macOS).

```
cmake -B build                      # downloads JUCE automatically
cmake --build build --config Release --target MixPilot_VST3
```
The plugin ends up in `build/MixPilot_artefacts/Release/VST3/MixPilot.vst3`.

Optional offline test (simulated kick/808/vocal/pad project):
`cmake -B build-test -DMIXPILOT_TESTS=ON && cmake --build build-test --target MixPilotTest`

## Honest limitations
- MixPilot judges **average** spectra over the listening period. Two parts that overlap in frequency but never play at the same time can still get flagged.
- Track types matter a lot. A wrong type means wrong expectations.
- Automatic fixes are corrective (cuts, level, HPF, mono lows). Creative choices are still yours, and that's why every fix is listed and can be dialled back.
- The limiter ceiling is sample-peak at -1 dBFS, which leaves margin for true-peak overs.

## Licence
MixPilot is built on JUCE 8, which is free for personal use under its starter/AGPL terms. If you ever sell it, check JUCE's licence.
