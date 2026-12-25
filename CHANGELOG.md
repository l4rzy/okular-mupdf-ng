# Changelog

Changes from 0.6.0 to 0.7.0.

### Highlights

- Added XPS and OpenXPS viewing, including text, links, outlines, fonts, and
  PDF export.
- Added Markdown and HTML export for ebooks in Okular and `mupdfng-cli`.
- Added configurable ebook line spacing and built-in CSS controls, including
  `mupdfng-cli --use-layout` support, and improved ebook layout, sizing,
  rendering, and theme previews.
- Added optional Bubblewrap sandbox isolation and profile selection, plus
  sandbox profile and protection reporting in `mupdfng-cli`.
- Added ECDSA P-384 certificate signing and default new certificates to
  RSA 3072, marking RSA 2048 and ECDSA P-256 as legacy options.
- Moved document processing to Paperbox, updated bundled MuPDF to 1.28.7 and
  boko to 0.6.0, and improved the bundled HTML engine.

### Fixes

- Fixed text selection and reading order in tables.
- Fixed PDF signing and flattened PDF font reporting and subsetting.
- Kept the worker running when background OCR or PDF export fails.
- Improved heuristic PDF table-of-contents generation.
- Preserved ebook reading position when changing layout, fixed CSS max-width
  handling, and refreshed cached layouts.
- Sped up metadata loading, signature verification, caching, and PDF page
  geometry handling, and rebuilt existing OCR and generated outline caches as
  needed.
- Improved resource cleanup on export, signing, OCR, and sandbox error paths.

### Build and documentation

- Removed the separate system-MuPDF build and dynamic package; builds now
  always use the bundled, patched MuPDF.
- Reported the Git commit and dirty state in Git builds and made sandbox
  capability reporting platform independent.
- Updated packaging, CI, documentation, translations, and the application icon.
