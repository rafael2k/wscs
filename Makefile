 ###############################################################################
 # Dream DRM receiver
 # Copyright (c) 2015
 #
 # Author(s):  Rafael Diniz
 #
 ###############################################################################
 #
 # This program is free software; you can redistribute it and/or modify it under
 # the terms of the GNU General Public License as published by the Free Software
 # Foundation; either version 2 of the License, or (at your option) any later
 # version.
 #
 # This program is distributed in the hope that it will be useful, but WITHOUT
 # ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 # FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
 # details.
 #
 # You should have received a copy of the GNU General Public License along with
 # this program; if not, write to the Free Software Foundation, Inc.,
 # 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 #
###############################################################################

# Makefile for drm content server
#
SHELL = /bin/sh
INSTALL = install
INSTALL_PROGRAM = $(INSTALL)
INSTALL_DATA = $(INSTALL) -m 644

DIRS = common sdc sdixml RSLib dcp mdigen
# the sets of directories to do various things in
BUILDDIRS = $(DIRS:%=build-%)
INSTALLDIRS = $(DIRS:%=install-%)
CLEANDIRS = $(DIRS:%=clean-%)
TESTDIRS = $(DIRS:%=test-%)

# the fdk-aac fork, a git submodule (git submodule update --init), built static with cmake
# into fdk-aac-build/prefix. FDK_PREFIX=<dir> uses an installed fork instead.
FDK_BUILD = $(CURDIR)/fdk-aac-build
ifeq ($(origin FDK_PREFIX), undefined)
FDK_PREFIX = $(FDK_BUILD)/prefix
FDK_STAMP = $(FDK_PREFIX)/lib/libfdk-xhe-aac.a
else
FDK_STAMP =
endif
export FDK_PREFIX

all: $(BUILDDIRS)
$(DIRS): $(BUILDDIRS)
$(BUILDDIRS):
	$(MAKE) -C $(@:build-%=%)

# test programs: sdixml links libcommon, dcp libsdixml, libcommon and librs; mdigen links
# all of them and fdk-aac
build-sdixml: build-common
build-dcp: build-common build-sdixml build-RSLib
build-mdigen: build-common build-sdc build-sdixml build-RSLib build-dcp $(FDK_STAMP)

fdk-aac: $(FDK_STAMP)
$(FDK_BUILD)/prefix/lib/libfdk-xhe-aac.a:
	@test -f fdk-aac/CMakeLists.txt || { echo "fdk-aac/ is empty: run git submodule update --init"; exit 1; }
	cmake -S fdk-aac -B $(FDK_BUILD) -DBUILD_SHARED_LIBS=OFF -DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_POSITION_INDEPENDENT_CODE=ON -DFDK_AAC_INSTALL_CMAKE_CONFIG_MODULE=OFF \
		-DCMAKE_INSTALL_PREFIX=$(FDK_BUILD)/prefix
	cmake --build $(FDK_BUILD) -j4
	cmake --install $(FDK_BUILD)

clean-fdk-aac:
	rm -rf $(FDK_BUILD)

build-utils: build-dev

install: $(INSTALLDIRS) all
$(INSTALLDIRS):
	$(MAKE) -C $(@:install-%=%) install

test: $(TESTDIRS) all
$(TESTDIRS):
	$(MAKE) -C $(@:test-%=%) test

clean: $(CLEANDIRS)
$(CLEANDIRS):
	$(MAKE) -C $(@:clean-%=%) clean


.PHONY: subdirs $(DIRS)
.PHONY: subdirs $(BUILDDIRS)
.PHONY: subdirs $(INSTALLDIRS)
.PHONY: subdirs $(TESTDIRS)
.PHONY: subdirs $(CLEANDIRS)
.PHONY: all install clean test fdk-aac clean-fdk-aac
