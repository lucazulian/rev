# Thin wrapper around CMake so every common task is one command.
#
#   make            build with ASan + UBSan (build/debug)
#   make release    optimised build (build/release)
#   make run        build the optimised application and open it: make run ARGS="review ."
#   make demo       the application against a stand-in for GitHub (tests/fake_github.py), with
#                   a pull request, an issue and a local repository to review; nothing of yours
#                   is touched, and no account is needed
#   make unit       unit tests and property tests under ASan/UBSan: the layers and the
#                   application's own logic (tests/test_*.c); no display needed
#   make headless   the layers under the application and their tests, with no window and
#                   no SDL3, FreeType or HarfBuzz: what builds on Linux (WERROR=ON)
#   make test       make unit, then the application driven by scripts under ASan/UBSan, and
#                   what it did checked: the command line, the inbox, a review sent, a local
#                   review, the agent's commands (needs a display)
#   make properties every property test with PROP_SCALE times its cases (default 20)
#   make mutate     mutation testing: make mutate SRC=src/app/store.c FILTER=settings_
#                   [MUTATE_ARGS=...]
#   make screenshots  macOS: the pictures of the README again, in documentation/screenshots
#   make app        macOS: build/Rev.app with its icon, for the Dock or /Applications
#   make install    link the program into PREFIX/bin (default ~/.local)
#   make format     clang-format the application's sources and the tests (src/app, tests)
#   make format-check  fail if they are not formatted
#   make werror     the debug build with warnings as errors, in build/werror
#   make check      everything a change must pass: format-check, werror, test
#   make ci-linux   the Linux jobs of GitHub in a container (needs Docker): make headless
#                   with clang and -Werror, then with gcc; CI_CC=gcc for one of them
#   make ci-linux-shell  a shell in that container, on the build of CI_CC (default clang)
#   make clean

ARGS ?=
PREFIX ?= $(HOME)/.local
PORT ?= 8765
SANITIZE := address,undefined
APP_SOURCES := $(wildcard src/app/*.c src/app/*.h tests/*.c tests/*.h)

.PHONY: all debug sanopt release run demo unit headless test properties mutate screenshots app install format format-check werror check ci-linux ci-linux-image ci-linux-shell clean

all: debug

build/debug/build.ninja:
	cmake -S . -B build/debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DREV_SANITIZE=$(SANITIZE)

build/release/build.ninja:
	cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release

debug: build/debug/build.ninja
	cmake --build build/debug
	@ln -sf build/debug/compile_commands.json compile_commands.json

release: build/release/build.ninja
	cmake --build build/release

run: release
	build/release/rev $(ARGS)

# A throwaway data folder and repositories, so nothing of the user's is touched.
demo: release
	@tests/make_fixture.sh build/demo
	@python3 tests/fake_github.py build/demo $(PORT) & server=$$!; \
		trap 'kill $$server 2>/dev/null' EXIT INT TERM; sleep 0.6; \
		REV_API_BASE=http://127.0.0.1:$(PORT) REV_TOKEN=ghp_demotoken \
		REV_CLONE_BASE=$(CURDIR)/build/demo/remotes REV_DATA_DIR=$(CURDIR)/build/demo/data \
		build/release/rev review build/demo/work

# Optimised, with ASan and UBSan: for the long runs.
build/sanopt/build.ninja:
	cmake -S . -B build/sanopt -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DREV_SANITIZE=$(SANITIZE)

sanopt: build/sanopt/build.ninja
	cmake --build build/sanopt

unit: debug
	build/debug/rev_tests $(FILTER)
	python3 tools/mutate.py --self-test

# The layers under the application and their tests, without SDL3, FreeType or HarfBuzz: what
# a machine with no window can build and run. WERROR=ON makes warnings errors.
WERROR ?= OFF
headless:
	cmake -S . -B build/headless -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DREV_APP=OFF \
		-DREV_SANITIZE=$(SANITIZE) $(if $(filter ON,$(WERROR)),-DCMAKE_C_FLAGS=-Werror)
	cmake --build build/headless
	build/headless/rev_tests $(FILTER)

test: unit
	@REV_TEST_PORT=$(PORT) tests/smoke.sh build/debug/rev build/test

# The property tests (those of tests/test_*.c with _prop_ in their name) with more cases
# than `make unit` gives them.
PROP_SCALE ?= 20
properties: sanopt
	REV_PROP_SCALE=$(PROP_SCALE) build/sanopt/rev_tests _prop_

# Mutants of SRC, each tested with `rev_tests FILTER`, in its own build folder build/mutate
# (configured like sanopt); see tools/mutate.py --help for MUTATE_ARGS.
SRC ?=
FILTER ?=
MUTATE_ARGS ?=
mutate:
	@test -n "$(SRC)" || (echo "usage: make mutate SRC=src/app/file.c FILTER=test_filter" && exit 2)
	python3 tools/mutate.py $(SRC) --filter '$(FILTER)' $(MUTATE_ARGS)

# From the fixture and the stand-in for GitHub, so they show nothing of the user's.
screenshots: release
	@REV_TEST_PORT=$(PORT) tests/screenshots.sh build/release/rev documentation/screenshots

# A bundle, so that macOS shows Rev as an application: its name in the menu
# bar and the Dock instead of the program's, and an icon in the Finder. The icon
# is drawn by the program itself (assets/logo.svg, in src/app/ui.c), at every
# size the icon set needs.
app: release
	@mkdir -p build/Rev.app/Contents/MacOS build/Rev.app/Contents/Resources build/rev.iconset
	@for s in 16 32 128 256 512; do \
		build/release/rev --write-icon build/rev.iconset/icon_$${s}x$${s}.png $$s; \
		build/release/rev --write-icon build/rev.iconset/icon_$${s}x$${s}@2x.png $$((s * 2)); \
	done
	@iconutil -c icns build/rev.iconset -o build/Rev.app/Contents/Resources/rev.icns
	@cp build/release/rev build/Rev.app/Contents/MacOS/rev
	@cp packaging/macos/Info.plist build/Rev.app/Contents/Info.plist
	@v=$$(build/release/rev --version | sed "s/^rev //"); \
		plutil -replace CFBundleShortVersionString -string $$v build/Rev.app/Contents/Info.plist && \
		plutil -replace CFBundleVersion -string $$v build/Rev.app/Contents/Info.plist
	@# The linker signs only the program, and that signature does not bind the
	@# Info.plist: macOS then sees a process with no bundle identifier and
	@# refuses its notifications. An ad-hoc signature of the whole bundle binds it.
	@codesign --force --sign - build/Rev.app
	@touch build/Rev.app
	@echo "built build/Rev.app (open it, or drag it to /Applications or the Dock)"

install: release
	@mkdir -p $(PREFIX)/bin
	ln -sf $(CURDIR)/build/release/rev $(PREFIX)/bin/rev

# Only src/app and tests: the other source folders are not formatted uniformly.
format:
	clang-format -i $(APP_SOURCES)

format-check:
	clang-format --dry-run --Werror $(APP_SOURCES)

# A folder of its own, so that build/debug is not rebuilt whole when switching.
werror:
	@[ -f build/werror/build.ninja ] || cmake -S . -B build/werror -G Ninja \
		-DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS=-Werror
	cmake --build build/werror

check:
	@for t in format-check werror test; do \
		echo "== make $$t"; $(MAKE) --no-print-directory $$t || exit 1; \
	done
	@echo "check: all passed"

# The Linux jobs of .github/workflows/ci.yml, in a container of the runner's Ubuntu
# (packaging/ci/Dockerfile): `make headless` with each compiler of CI_CC, clang with -Werror
# and gcc without, as the workflow's matrix. The repository is mounted, not copied, and each
# compiler has its build folder in build/ci-linux, mounted where the container expects build/:
# the builds of this machine are not touched and a second run rebuilds only what changed. Like
# the matrix, a compiler that fails does not stop the other.
CI_CC ?= clang gcc
CI_IMAGE := rev-ci-linux
CI_RUN = docker run --rm $(2) --user $$(id -u):$$(id -g) -e HOME=/tmp -e CC=$(1) \
	-e GIT_CONFIG_COUNT=1 -e GIT_CONFIG_KEY_0=safe.directory -e GIT_CONFIG_VALUE_0=/src \
	-v "$(CURDIR)":/src -v "$(CURDIR)/build/ci-linux/$(1)":/src/build $(CI_IMAGE)

ci-linux-image:
	@docker build -q -t $(CI_IMAGE) - < packaging/ci/Dockerfile > /dev/null

ci-linux: ci-linux-image
	@failed=""; for cc in $(CI_CC); do \
		[ $$cc = clang ] && werror=ON || werror=OFF; \
		echo "== ci-linux: $$cc (WERROR=$$werror)"; \
		mkdir -p build/ci-linux/$$cc; \
		$(call CI_RUN,$$cc) make headless WERROR=$$werror || failed="$$failed $$cc"; \
	done; \
	if [ -n "$$failed" ]; then echo "ci-linux: failed with$$failed"; exit 1; fi; \
	echo "ci-linux: passed with $(CI_CC)"

# A shell where `make ci-linux` ran, to run one test again or a debugger on it.
ci-linux-shell: ci-linux-image
	@mkdir -p build/ci-linux/$(firstword $(CI_CC))
	@$(call CI_RUN,$(firstword $(CI_CC)),-it) bash

clean:
	rm -rf build compile_commands.json
