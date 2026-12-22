# SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
# SPDX-License-Identifier: BSD-3-Clause
# COPR "make_srpm" method, same pattern as cute-browser:
#   make -f .copr/Makefile srpm outdir="<resultdir>" spec="<spec>"
# make-tarball.sh puts cute-brightness-<version>.tar.gz in the repo root,
# which is also _sourcedir, so the spec's Source0 resolves there.
# .copr/ and specs/ travel inside the tarball (harmless; not installed).
srpm:
	bash ./make-tarball.sh
	rpmbuild -bs --define "_sourcedir $(CURDIR)" --define "_srcrpmdir $(outdir)" $(spec)
