Changes since 0.5.0.

### Highlights

- Added DRM-free AZW3 and single-container KFX books, plus XPS/OpenXPS viewing
  and PDF export.
- Added ebook conversion and export options in Okular and the command-line
  tool, including ePUB/AZW3 conversion and HTML and Markdown export.
- Added configurable previews for internal links, including resizable and
  pinnable preview windows.
- Added per-document theme, ebook layout, and PDF OCR settings, including
  ebook line spacing and built-in CSS controls, with an option to restore
  global defaults.
- Added XFDF/XML annotation import with undo and redo support.
- Added optional Bubblewrap sandboxing on Linux and sandbox status reporting.
- Added ECDSA P-384 signing certificates and default certificate generation
  to RSA 3072, keeping RSA 2048 and ECDSA P-256 as legacy options.

### Fixes

- Improved ebook opening speed, image and text layout, navigation, and
  asynchronous PDF export.
- Fixed tiled rendering artifacts and improved native PDF printing.
- Preserved passwords when reopening encrypted documents after sandbox changes.
- Fixed text selection in tables, PDF signing, and font reporting and
  subsetting in flattened PDF exports.
- Improved cache handling and resource cleanup in ebook export, PDF signing,
  OCR, and sandbox setup; background jobs no longer terminate the worker on
  failure.

### Build and documentation

- Moved document processing to Paperbox and added Rust dependencies for Kindle
  support.
- Added Arch Linux OBS packaging and optional Bubblewrap support.
- Removed the separate system-MuPDF build and package variants; builds now
  always use the bundled, patched MuPDF.
- Added LLVM coverage reports and SonarCloud analysis, and expanded CI and
  regression tests.
- Updated distribution recipes, documentation, and translations. Debian and
  Ubuntu packages are now distributed through OBS.
