# JC2 Independent Tether

Preview for the Win32 Steam executable 1.0.0.2. Use the bound Grapple action for traversal and Dual-Hook. Rico can grapple while one completed tether stays connected. A successful new tether replaces the previous one.

Advanced Configurator's diagnostics and native call sites show that its multi-tether feature preserves completed wires across the fire and impact callbacks by restoring their lifetime in the existing wire list. JC2 already tracks Rico's current wire separately from that list. This plugin uses the native list and stops the stock grapple checks from treating a finished tether as Rico's current line. On release, the native target finder checks for a second anchor before the dual-hook action starts.

See [installation and playtest steps](INSTALL.md).

## Build

```powershell
cmake -S . -B build -A Win32
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix releases/0.1.0-preview
```
