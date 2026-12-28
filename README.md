# Arch Task Manager

One app that does what Windows Task Manager does. Open it with **Ctrl+Shift+Esc** or from the application menu.

| Page | What it does |
|---|---|
| Processes | Apps, background and system processes, with CPU, memory, disk, network and GPU use. End task, efficiency mode, run new task |
| Performance | Live graphs for the processor (overall or per core), memory, disks, networks and graphics. Double-click a graph for a small graph-only window |
| App history | What each app has used, day by day |
| Startup apps | Turn off what starts when you sign in |
| Users | The same figures, for each person. Lock, sign out, manage accounts |
| Details | Every process. Priority, processors to use, suspend and resume, end with everything it started |
| Services | Start, stop, restart, and read the logs |
| Settings | Start page, update speed, colours, always on top, tray |

Click a column heading to put whatever is using the most at the top, and again to turn it round. On Processes, **Name** brings the groups back.

Hold **Ctrl** to stop the lists moving. **Ctrl+F** searches, **Ctrl+N** runs a new task, **Delete** ends the selected one, **F5** updates now, and **Ctrl+Tab** goes to the next page. Right-click a heading for more columns.

## Limits

- Without your password, network use per app counts only your own apps' TCP connections, and other users' disk use is hidden. **Show everything** asks for the password and fills those in until you close the app.
- App history counts only while the app is open, unless you turn on background recording in Settings.
- There is no "startup impact" column: Linux doesn't measure it.

## Files

`./install.sh` builds and installs it for you only; `./install.sh --remove` uninstalls. `tests/run.sh` runs the tests, which only ever act on programs and services they create themselves. The window tests run on an invisible KWin desktop.

Needs Qt 6 (Widgets, Svg, D-Bus) and a C++20 compiler. It's made for KDE Plasma 6 on Wayland, with systemd. Per-app GPU use and the graphics figures were only tried on AMD.

## Licence

MIT: see [LICENSE](LICENSE).
