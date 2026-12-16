%global app_id io.github.b43NnUNF4vidFYFhpqaLWy2ANawtRbMtUXZY9Pf.jumpdf

Name:           jumpdf
Version:        1.3.0
Release:        1%{?dist}
Summary:        Keyboard-focused PDF viewer

License:        MIT
URL:            https://github.com/aaeioua/jumpdf
Source0:        %{url}/archive/v%{version}/%{name}-%{version}.tar.gz

BuildRequires:  gcc
BuildRequires:  gettext
BuildRequires:  meson >= 1.3.0
BuildRequires:  pkgconfig(gtk4) >= 4.14
BuildRequires:  pkgconfig(poppler-glib) >= 24.02
BuildRequires:  pkgconfig(sqlite3) >= 3.42
# Meson's tests validate the desktop file and the metainfo if these are there
BuildRequires:  appstream
BuildRequires:  desktop-file-utils

Requires:       hicolor-icon-theme

%description
jumpdf is a keyboard-focused PDF viewer for documents you read out of order,
such as a textbook where a proof cites lemmas and definitions from earlier
chapters. jumpdf keeps each place you're reading as a mark, and you switch
between marks instead of scrolling back to find your place.

%prep
%autosetup
sed -n '/MIT License/,/^  SOFTWARE\.$/{s/^  //;p}' src/toml.h > LICENSE.tomlc99
grep -q '^Copyright (c) CK Tan$' LICENSE.tomlc99

%build
export CFLAGS="%{build_cflags} -DG_DISABLE_ASSERT"
%meson
%meson_build

%install
%meson_install

%check
%meson_test

%files
%license LICENSE LICENSE.tomlc99
%doc README.md docs/configuration.md
%{_bindir}/%{name}
%{_datadir}/%{name}/
%{_datadir}/applications/%{app_id}.desktop
%{_datadir}/icons/hicolor/512x512/apps/%{app_id}.png
%{_mandir}/man1/%{name}.1*
%{_metainfodir}/%{app_id}.metainfo.xml

%changelog
* Tue Dec 15 2026 aaeioua <77827828+aaeioua@users.noreply.github.com> - 1.3.0-1
- Initial package
