# include/ - public API

- `infinityloader/loader.h` is the **C ABI** used by EEex-Android (separately built). Changing it is a
  breaking change: bump `IL_ABI_VERSION`, use a `!` commit, update EEex-Android.
- Other headers are the C++ API used inside this library (`il::` namespace, `Status` returns).
- Headers must document *why*, not just *what* (see existing files for the expected depth).
- No exceptions, RTTI or STL types in anything that crosses the C ABI.
