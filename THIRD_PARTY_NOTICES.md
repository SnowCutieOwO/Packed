# Third-party notices

Packed's own source code is distributed under the MIT License in [LICENSE](LICENSE).
The following components are included in the built executables under their own terms.

## 7-Zip 26.06 (x64)

- Files: `third_party/7zip/7z.exe`, `third_party/7zip/7z.dll`, `third_party/7zip/License.txt`
- Author: Igor Pavlov and the 7-Zip contributors
- Project: <https://www.7-zip.org/>
- License: GNU LGPL 2.1 or later, with the unRAR restriction applying to RAR decoding.
- Usage: Packed invokes the unmodified 7-Zip console host for archiving and extraction, and embeds the x64 engine in the SFX and its template.
- The complete upstream license is reproduced in `third_party/7zip/License.txt` and is also available from the About page and from inside the SFX runtime resources.

The compressed resource container added by this project (`tools/rcpack.cpp` and
`LoadPackedResourceBytes`) is part of Packed and does not alter 7-Zip.

## Microsoft Visual C++ runtime

The binaries are statically linked with the MSVC runtime (`/MT`). Redistribution
of that runtime is governed by the license for the Visual Studio Build Tools used
to build the binaries. No Microsoft source files or SDK files are redistributed
in this repository.

## Artwork and screenshots

The icons in `resources/` and `assets/icons/` and the showcase images in
`resources/showcase/` are part of the Packed project and are provided under the
same MIT License.

