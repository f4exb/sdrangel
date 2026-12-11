# External dependencies

SDRangel can either use prebuilt third-party libraries installed on the system or build them from source using CMake's `ExternalProject` support.

Two independent CMake options control this behavior:

- `ENABLE_EXTERNAL_LIBRARIES` controls which third-party libraries are built from source.
- `EXTERNAL_UPDATE` controls whether existing external projects are checked for upstream updates after their initial checkout (to save time during subsquinet builds).

## Selecting external libraries

The `ENABLE_EXTERNAL_LIBRARIES` option accepts three values:

| Value | Behavior |
|-------|----------|
| `ON`  | Build most required third-party libraries from source. |
| `AUTO` | Build only third-party libraries that aren't already available on the system. |
| `OFF` | Use prebuilt system libraries. |

The default is `OFF`.

For example:

```bash
cmake -DENABLE_EXTERNAL_LIBRARIES=ON .
```

On Windows, external libraries are always built from source, regardless of this setting.

## Updating external projects

External projects are initially downloaded and built as needed. By default, subsequent builds do not check upstream repositories for updates. This keeps incremental builds fast and avoids unnecessary network access.

### Normal builds

Nothing to do. Edit your code and run:

```bash
make
```

If you change a tag, URL, or CMake argument for an external project in `external/CMakeLists.txt`, only that project is rebuilt on the next `make`.

### Checking for upstream updates

To check upstream repositories for updates to existing external projects:

```bash
cmake -DEXTERNAL_UPDATE=ON .
make
cmake -DEXTERNAL_UPDATE=OFF .
```

Turn it back off afterwards. Otherwise, subsequent builds will continue checking upstream for updates.

This setting does not affect initial downloads.

### Forcing a clean rebuild of one project

Delete its stamp and source directories under the build tree's external folder, then run `make`.

For example, for codec2:

```bash
rm -rf <build>/external/codec2
make
```
