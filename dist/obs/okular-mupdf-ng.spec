# SPDX-License-Identifier: GPL-3.0-or-later

# Keep these values in sync with thirdparty/paperbox/cmake/mupdf.version and dist/obs/_service.
%global mupdf_version 1.28.7
%global mupdf_sha256 4052527c5064dc15033f8c2d842665afd409be520c9f52945ef703e5dec9d3ea
%global __builddir build
%global __builder ninja
%global tessdata_dir %{_datadir}/tessdata
%global tessdata_package tesseract-ocr-traineddata-eng

%bcond_without tests

Name:           okular-mupdf-ng
Version:        0.6.8
Release:        0%{?dist}
Summary:        Secure and fast MuPDF-based backend for Okular
License:        AGPL-3.0-or-later AND GPL-3.0-or-later AND OFL-1.1 AND BSD-2-Clause
URL:            https://github.com/l4rzy/okular-mupdf-ng
# The OBS tar_scm service bundles the Paperbox revision recorded by the tag.
Source0:        %{name}-%{version}.tar.gz
Source1:        https://github.com/ArtifexSoftware/mupdf-downloads/releases/download/%{mupdf_version}/mupdf-%{mupdf_version}-source.tar.gz
Source2:        vendor.tar.gz
BuildRequires:  cmake >= 3.20
BuildRequires:  binutils
BuildRequires:  cargo >= 1.91
BuildRequires:  rust >= 1.91
BuildRequires:  gcc-c++
BuildRequires:  make
BuildRequires:  patch
BuildRequires:  pkgconfig
BuildRequires:  gettext-tools
BuildRequires:  ninja
BuildRequires:  kf6-extra-cmake-modules >= 6.3.0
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
BuildRequires:  dejavu-fonts
# Resolve the language data package's alternative engine dependency for OBS.
BuildRequires:  libtesseract5
BuildRequires:  mozilla-nss-tools
BuildRequires:  openssl
BuildRequires:  %{tessdata_package}
BuildRequires:  cmake(Qt6Test)
%endif
Requires:       okular
Recommends:     %{tessdata_package}

%description
Supports PDF, XPS, OpenXPS, ePUB, legacy MOBI, DRM-free AZW3, and
single-container KFX.
Document parsing, rendering, and OCR run in a separate sandboxed worker.
Includes the mupdfng-cli command-line utility.

%prep
printf '%s  %s\n' '%{mupdf_sha256}' '%{SOURCE1}' | sha256sum --check --status
%setup -q -a 1 -a 2
mv mupdf-%{mupdf_version}-source thirdparty/paperbox/thirdparty/
test "$(sed -n '1p' thirdparty/paperbox/cmake/mupdf.version)" = '%{mupdf_version}'
test "$(sed -n '2p' thirdparty/paperbox/cmake/mupdf.version)" = '%{mupdf_sha256}'
sed -i 's/\r$//' thirdparty/paperbox/thirdparty/allura/OFL.txt

%build
export CARGO_NET_OFFLINE=true
%cmake -G Ninja \
    -DKDE_INSTALL_LIBDIR:PATH=%{_lib} \
    -DKDE_INSTALL_USE_QT_SYS_PATHS:BOOL=ON \
    -DUSE_SYSTEM_MUPDF:BOOL=OFF \
    -DBUILD_TESTING:BOOL=%{with tests} \
    -DENABLE_BUILD_TREE_WORKER:BOOL=OFF \
    -DENABLE_MU_DEBUG:BOOL=OFF \
    -DDISABLE_WORKER_SANDBOX:BOOL=OFF \
    -DTESSDATA_DIR:PATH=%{tessdata_dir}
%cmake_build

%install
%cmake_install
%if !0%{?_enable_debug_packages}
# Strip runtime files when OBS debug package generation is disabled.
%{__strip} --strip-unneeded --preserve-dates \
    "%{buildroot}%{_bindir}/mupdfng-cli" \
    "%{buildroot}%{_libdir}/okular-mupdf-ng/paperbox-worker" \
    "%{buildroot}%{_libdir}/qt6/plugins/okular_generators/okularGenerator_mupdfng.so"
%endif
# RPM installs the canonical license copies separately.
rm -r "%{buildroot}%{_datadir}/doc/%{name}"
%find_lang okular_mupdfng

%check
%if %{with tests}
export CARGO_NET_OFFLINE=true
ctest --test-dir %{__builddir} --output-on-failure --parallel %{_smp_build_ncpus}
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
