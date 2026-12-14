# M_*.lua test set (ADR-0009 facts 15-19)

Throw-away Lua files used to find out how the stock engine treats imported `override/M_*.lua` files. They are
diagnostics, not mods: each one appends a tag to the global `eeex_probe_marker`, whose text is built lazily
(`__tostring`), so a reader that looks later still sees the current counters.

## How the results were obtained

1. In the game: *Options -> Data Folder -> Select Folder* once (grants the game access to `Documents/<Game>`).
2. Copy the files you want to test into `<Data Folder>/override/`. An ordinary file manager works (reported by the project owner); the measured runs used `adb push`.
3. Press *Import* in the same screen (it mirrors `override/` into the game's own files folder).
4. Restart the game. To read the marker, use a build that has the EEex-Android probe
   (`adb shell setprop debug.eeex.lua_probe 1`, then `adb logcat -v time -s EEex:V`, line `lua probe [after 150 updates]`).
   Without the probe, the files still run; only the reporting needs it.
5. Clean up: delete the files from `override/`, press *Import* again (that empties the game's copy), remove the folder.

Order check: pushing the files in reverse alphabetical order still ran them alphabetically (ADR-0009 fact 16).

Do not keep `M_err1.lua` and `M_err2.lua` installed: each shows a dialog at every start until dismissed.
File names must fit the 8-character resource-name limit (`CResRef`; a 13-character name did not run, 8-character ones
did); `X_d.lua` and `M_longer_name.lua` are negative controls and are expected not to run.
