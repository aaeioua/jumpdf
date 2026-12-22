%global app_id io.github.b43NnUNF4vidFYFhpqaLWy2ANawtRbMtUXZY9Pf.jumpdf

Name:           jumpdf
Version:        1.3.1
Release:        1%{?dist}
Summary:        PDF viewer for keyboard-focused, multi-window workflows with auto-updated marks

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
jumpdf is a PDF viewer for keyboard-focused, multi-window workflows with
auto-updated marks.

Suppose you're reading a proof that cites a lemma from several chapters ago.
You check the lemma, go back to the proof, read a few more lines and need the
lemma again, so you keep jumping back and forth until you've finished the
proof. In other keyboard-focused PDF viewers like sioyek and zathura, you can
mark both places instead of scrolling between them, but a mark stays where you
set it, so each time you leave the proof, you have to set its mark again,
otherwise jumping back takes you to an earlier place than where you stopped
reading.

In jumpdf, you're always on a mark, and it moves with you as you read, so you
can jump back and forth without setting marks again. Keep the proof on one mark
and the lemma on another, and quickly switch between the two with a single key.
If you also need to check a definition, put it on a third mark and jump
straight to any of the three.

Now say you're also solving an exercise, which needs a theorem and an example.
With only a single set of marks, these get mixed up with the ones for the
proof, so jumpdf has groups of marks. Keep the proof and its references in one
group and the exercise in another, and jump between them. To see both at once,
open one of the groups in a new window. Each document has 9 groups of 9 marks.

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
* Tue Dec 22 2026 aaeioua <77827828+aaeioua@users.noreply.github.com> - 1.3.1-1
- Update to 1.3.1

* Tue Dec 15 2026 aaeioua <77827828+aaeioua@users.noreply.github.com> - 1.3.0-1
- Initial package
