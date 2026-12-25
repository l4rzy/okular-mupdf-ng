# SPDX-License-Identifier: GPL-3.0-or-later

# Keep these values in sync with thirdparty/paperbox/cmake/mupdf.version.
%global mupdf_version 1.28.7
%global mupdf_sha256 4052527c5064dc15033f8c2d842665afd409be520c9f52945ef703e5dec9d3ea
# Match the Paperbox submodule commit recorded by the release tag.
%global paperbox_commit c5daa7ad63efd5e51dbef07e45408432957fa801
%global _vpath_builddir build
%global tessdata_dir %{_datadir}/tesseract/tessdata
# Work around unresolved debug-info references when GCC LTO links libpaperbox.a.
%global _lto_cflags %{nil}

%bcond_without tests

Name:           okular-mupdf-ng
Version:        0.7.0
Release:        1%{?dist}
Summary:        Secure and fast MuPDF-based backend for Okular
License:        AGPL-3.0-or-later AND GPL-3.0-or-later AND OFL-1.1 AND BSD-2-Clause
URL:            https://github.com/l4rzy/okular-mupdf-ng
Source0:        %{url}/archive/refs/tags/v%{version}.tar.gz#/%{name}-%{version}.tar.gz
Source1:        https://github.com/ArtifexSoftware/mupdf-downloads/releases/download/%{mupdf_version}/mupdf-%{mupdf_version}-source.tar.gz
Source2:        https://github.com/l4rzy/paperbox/archive/%{paperbox_commit}.tar.gz#/paperbox-%{paperbox_commit}.tar.gz

BuildRequires:  cmake >= 3.20
BuildRequires:  cargo >= 1.91
BuildRequires:  rust >= 1.91
BuildRequires:  cmake-rpm-macros
BuildRequires:  extra-cmake-modules >= 6.3.0
BuildRequires:  gcc-c++
BuildRequires:  gettext
BuildRequires:  make
BuildRequires:  ninja-build
BuildRequires:  patch
BuildRequires:  pkgconf-pkg-config
BuildRequires:  cmake(KF6Config)
BuildRequires:  cmake(KF6ConfigWidgets)
BuildRequires:  cmake(KF6CoreAddons)
BuildRequires:  cmake(KF6I18n)
BuildRequires:  cmake(KF6KIO)
BuildRequires:  cmake(KF6WidgetsAddons)
BuildRequires:  cmake(KF6XmlGui)
BuildRequires:  cmake(Okular6)
BuildRequires:  cmake(Qt6Concurrent)
BuildRequires:  cmake(Qt6Core)
BuildRequires:  cmake(Qt6Gui)
BuildRequires:  cmake(Qt6Network)
BuildRequires:  cmake(Qt6PrintSupport)
BuildRequires:  cmake(Qt6Xml)
BuildRequires:  pkgconfig(freetype2)
BuildRequires:  pkgconfig(libbrotlidec)
BuildRequires:  pkgconfig(libbrotlienc)
BuildRequires:  pkgconfig(libjpeg)
BuildRequires:  pkgconfig(libseccomp)
BuildRequires:  pkgconfig(libmd)
BuildRequires:  pkgconfig(nss)
BuildRequires:  pkgconfig(zlib)
%if %{with tests}
BuildRequires:  cmake(Qt6Test)
BuildRequires:  dejavu-fonts-all
BuildRequires:  nss-tools
BuildRequires:  openssl
BuildRequires:  tesseract-langpack-eng
%endif
Requires:       okular
Recommends:     tesseract-langpack-eng

%description
Supports PDF, XPS, OpenXPS, ePUB, legacy MOBI, DRM-free AZW3, and
single-container KFX.
Document parsing, rendering, and OCR run in a separate sandboxed worker.
Includes the mupdfng-cli command-line utility.

%prep
printf '%s  %s\n' '%{mupdf_sha256}' '%{SOURCE1}' | sha256sum --check --status
%setup -q -a 1
mkdir -p thirdparty/paperbox
tar -xzf '%{SOURCE2}' --strip-components=1 -C thirdparty/paperbox
printf '%s\n' '%{paperbox_commit}' > cmake/paperbox-revision.txt
mv mupdf-%{mupdf_version}-source thirdparty/paperbox/thirdparty/
test "$(sed -n '1p' thirdparty/paperbox/cmake/mupdf.version)" = '%{mupdf_version}'
test "$(sed -n '2p' thirdparty/paperbox/cmake/mupdf.version)" = '%{mupdf_sha256}'
sed -i 's/\r$//' thirdparty/paperbox/thirdparty/allura/OFL.txt

%build
# Enable Internet access in the COPR project's build options for Cargo.
cargo fetch --locked --manifest-path thirdparty/paperbox/src/worker/engine/kindle/Cargo.toml
%cmake -G Ninja \
    -DKDE_INSTALL_LIBDIR:PATH=%{_lib} \
    -DKDE_INSTALL_SBINDIR:PATH=%{_sbindir} \
    -DKDE_INSTALL_USE_QT_SYS_PATHS:BOOL=ON \
    -DBUILD_TESTING:BOOL=%{with tests} \
    -DENABLE_LTO:BOOL=OFF \
    -DENABLE_BUILD_TREE_WORKER:BOOL=OFF \
    -DENABLE_MU_DEBUG:BOOL=OFF \
    -DDISABLE_WORKER_SANDBOX:BOOL=OFF \
    -DTESSDATA_DIR:PATH=%{tessdata_dir}
%cmake_build

%install
%cmake_install
# RPM installs the canonical license copies separately.
rm -r "%{buildroot}%{_datadir}/doc/%{name}"
%find_lang okular_mupdfng

%check
%if %{with tests}
ctest --test-dir %{_vpath_builddir} --output-on-failure --parallel %{_smp_build_ncpus}
%endif

%files -f okular_mupdfng.lang
%license COPYING thirdparty/paperbox/thirdparty/mupdf-COPYING thirdparty/paperbox/thirdparty/allura/OFL.txt thirdparty/paperbox/thirdparty/xxhash/xxHash-LICENSE
%doc README.md INSTALL.md MATURITY.md
%{_bindir}/mupdfng-cli
%dir %{_libdir}/okular-mupdf-ng
%{_libdir}/okular-mupdf-ng/paperbox-worker
%{_libdir}/qt6/plugins/okular_generators/okularGenerator_mupdfng.so
%{_datadir}/config.kcfg/mupdfngsettings.kcfg
%{_datadir}/icons/hicolor/scalable/apps/mupdfng.svg
%dir %{_datadir}/okular-mupdf-ng
%{_datadir}/okular-mupdf-ng/Allura-Regular.ttf

%changelog
* Fri Dec 25 2026 l4rzy <me@23ro.org> - 0.7.0-1
- Update to version 0.7.0.
- Add HTML export for ebooks in Okular and mupdfng-cli.
- Apply ebook line spacing and built-in CSS settings in mupdfng-cli --use-layout.
- Update bundled Paperbox with improved HTML generation.
- Remove the separate system-MuPDF build and dynamic package.
- Refresh the application icon, documentation, and translations.

* Thu Dec 17 2026 l4rzy <me@23ro.org> - 0.6.9-1
- Update to version 0.6.9.
- Update bundled Paperbox with reduced empty-link sweeps and scoped worker budgets.
- Replace deprecated KConfig sync calls with syncNow on KF6 6.33+.

* Fri Dec 11 2026 l4rzy <me@23ro.org> - 0.6.8-1
- Update to version 0.6.8.
- Update bundled Paperbox and improve sandbox status reporting.
- Add ECDSA P-384 certificate signing and default new certificates to RSA 3072.
- Refresh the application icon and documentation.

* Thu Dec 03 2026 l4rzy <me@23ro.org> - 0.6.7-1
- Fetch the pinned Paperbox sources separately in Fedora COPR builds.
- Disable LTO in Fedora COPR builds to avoid GCC linker errors.

* Wed Dec 02 2026 l4rzy <me@23ro.org> - 0.6.6-1
- Use Paperbox for document processing and update bundled MuPDF to 1.28.7.
- Load PDF page geometry faster and skip form updates on pages without annotations.
- Select the optional Bubblewrap profile with MUPDFNG_WORKER_SANDBOX=bwrap.

* Fri Nov 20 2026 l4rzy <me@23ro.org> - 0.6.5-1
- Fix text selection and reading order in tables.
- Keep the worker running when background OCR or PDF export fails.
- Speed up metadata loading, signature verification, and caching.
- Rebuild existing OCR and generated PDF outline caches as needed.

* Sun Nov 15 2026 l4rzy <me@23ro.org> - 0.6.4-1
- Update to version 0.6.4.
- Add optional Bubblewrap isolation for the worker.
- Report sandbox profiles and protections with mupdfng-cli sandbox and --json.
- Improve heuristic PDF table-of-contents generation.
- Fix PDF font reporting and font subsetting in flattened PDF exports.
- Fix ebook CSS max-width handling and refresh cached layouts.

* Thu Nov 12 2026 l4rzy <me@23ro.org> - 0.6.3-1
- Update to version 0.6.3.
- Add Markdown export for ebooks in Okular and mupdfng-cli.
- Add ebook line-spacing controls and an option to ignore built-in styles.
- Improve ebook default styles and simplify EPUB cache identity.
- Add custom export icons and update certificate-store API compatibility.
- Report the Git commit and dirty state in Git builds.

* Sat Nov 07 2026 l4rzy <me@23ro.org> - 0.6.2-1
- Update to version 0.6.2.
- Improve EPUB layout, sizing, and rendering; preserve reading position when changing layout.
- Add theme preview icons and restore Okular's default PDF export format.
- Fix PDF signing and improve worker-client cache handling.
- Update the bundled ebook conversion library to boko 0.6.0.

* Fri Nov 06 2026 l4rzy <me@23ro.org> - 0.6.1-1
- Update to version 0.6.1.
- Add XPS and OpenXPS support with text, links, fonts, outlines, and PDF export.
- Report progress during asynchronous PDF export.
- Make sandbox capability reporting platform independent.

* Sun Nov 01 2026 l4rzy <me@23ro.org> - 0.6.0-1
- Update to version 0.6.0.
- Enable native PDF print previews and direct PDF print-to-file output.
- Keep ebook PDF export asynchronous for documents opened from data.
- Preserve EPUB layout caches across unrelated application releases.
- Fix resource cleanup on export, signing, OCR, and sandbox error paths.

* Fri Oct 30 2026 l4rzy <me@23ro.org> - 0.5.9-1
- Update to version 0.5.9.
- Improve EPUB opening speed by loading links as needed.
- Fix floating image placement and text wrapping in ebooks.
- Prevent excessive memory use when loading corrupted table-of-contents caches.
- Make the link-preview pin button easier to click.
- Update Vietnamese translations.
- Improve source code readability.

* Thu Oct 29 2026 l4rzy <me@23ro.org> - 0.5.8-1
- Update to version 0.5.8.
- Add per-document theme, ebook layout, and OCR settings.
- Add draggable, pinnable link previews.
- Fix ebook background colors and CSS attribute selectors.
- Preserve passwords when reopening withheld encrypted documents.

* Wed Oct 28 2026 l4rzy <me@23ro.org> - 0.5.7-1
- Update to version 0.5.7.
- Add ePUB to AZW3 and Kindle to ePUB export.
- Fix oversized block images in ebook layout.

* Wed Oct 28 2026 l4rzy <me@23ro.org> - 0.5.6-1
- Update to version 0.5.6.
- Fix source package version consistency.

* Tue Oct 27 2026 l4rzy <me@23ro.org> - 0.5.5-1
- Update to version 0.5.5.
- Add experimental DRM-free AZW3 and single-container KFX support via boko.
- Preserve AZW3 styles, embedded fonts, links, and TOC during rendering and PDF export.

* Sun Oct 25 2026 l4rzy <me@23ro.org> - 0.5.4-1
- Update to version 0.5.4.
- Add XFDF/XML annotation import from the Edit menu with undo/redo support.
- Refine direct runtime dependencies.

* Sat Oct 24 2026 l4rzy <me@23ro.org> - 0.5.3-1
- Update to version 0.5.3.
- Fix tile boundary padding and fit oversized tiled render requests.
- Avoid distorted tiles after zoom changes when render cancellation is disabled.

* Fri Oct 23 2026 l4rzy <me@23ro.org> - 0.5.2-1
- Update to version 0.5.2.
- Add configurable link previews with scrolling, dragging, and flick gestures.
- Add theme and link-preview status notifications.

* Thu Oct 22 2026 l4rzy <me@23ro.org> - 0.5.0-1
- Update to version 0.5.0.
- Improve OCR scheduling, render cancellation tests, and export lifecycle handling.

* Wed Oct 21 2026 l4rzy <me@23ro.org> - 0.4.9-1
- Update to version 0.4.9.
- Refactor for readability.
- Use a pixmap for the dark theme instead of accessibility inversion, improving selection in dark mode.

* Tue Oct 20 2026 l4rzy <me@23ro.org> - 0.4.8-1
- Support icon and custom image stamps embedded in PDFs; add native stamp colors.
- Share one menu controller per window and preserve menu order across tab switches.
- Display annotation operation errors in the GUI

* Mon Oct 19 2026 l4rzy <me@23ro.org> - 0.4.6-1
- Add Fedora COPR packaging.
