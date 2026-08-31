# Omaport — the only entry points you need.
#
#   make build      configure and compile
#   make smoke      the headless offscreen suite, in parallel
#   make check      build + smoke + lint of what changed
#   make check-all  the same, linting the whole tree; what runs before a commit
#   make install    install to ~/.local
#   make clean      remove the build directory

BUILD_DIR  ?= build
BUILD_TYPE ?= RelWithDebInfo
PREFIX     ?= $(HOME)/.local
GENERATOR  ?= Ninja
JOBS       ?= $(shell nproc 2>/dev/null || echo 1)

CMAKE      ?= cmake
CTEST      ?= ctest
CCACHE     ?= ccache
CLANG_TIDY ?= clang-tidy
CLAZY      ?= clazy-standalone

LINT_SOURCES := $(wildcard src/*.cpp tests/*.cpp)

# Which of them to lint. `changed` is the everyday loop -- the files that differ
# from the branch point, which is seconds; `all` is the whole tree, which is
# what `make check-all` runs. Neither weakens the rule that a finding fails the
# build: they differ only in how much is looked at, and the full sweep still
# happens before anything is committed.
#
# HEAD, not origin/master. The base was origin/master until it was found to be
# many commits behind the local branch, which quietly turned every `make check`
# into a full-tree lint -- the exact cost this scope exists to avoid, and
# invisible because it still printed "passed". A base that drifts is a base that
# lies about how much work it is doing.
# A changed header is linted through its sibling .cpp, because a header is not a
# translation unit and clang-tidy cannot be pointed at one on its own.
LINT_SCOPE ?= changed

define lint_files
	if [ "$(LINT_SCOPE)" = all ] || ! git rev-parse --git-dir >/dev/null 2>&1; then \
		printf '%s\n' $(LINT_SOURCES); \
	else \
		base=$$(git rev-parse --verify --quiet HEAD); \
		{ git diff --name-only --diff-filter=d "$$base" -- src tests; \
		  git ls-files --others --exclude-standard -- src tests; } \
		| sed 's/\.h$$/.cpp/' \
		| grep '\.cpp$$' \
		| sort -u \
		| while read -r file; do [ -f "$$file" ] && printf '%s\n' "$$file"; done; \
	fi
endef

# clazy's own default, level0 + level1, minus one check that does not run here.
# qcolor-from-literal aborts clazy outright -- an assertion inside clang, not a
# finding:
#
#   Expr.h:1868: llvm::StringRef clang::StringLiteral::getString() const:
#   Assertion `(isUnevaluated() || getCharByteWidth() == 1)' failed.
#
# It assumes a narrow char literal and meets `QColor::fromString(QStringLiteral(
# "#101010"))` in tests/theme_tests.cpp, which is UTF-16. A crashing check takes
# the whole file's analysis with it, so the other checks are worth more than this
# one. Nothing here is a finding being hidden; try removing it when clazy is next
# updated.
CLAZY_CHECKS ?= level0,level1,no-qcolor-from-literal

# clang-tidy reads .clang-tidy at the repository root: the checks, the
# warnings-as-errors rule and the one CheckOption all live there, so `make tidy`
# and whatever clangd your editor runs enforce exactly the same thing. See that
# file for why each exclusion is there.

# Qt tests need a platform plugin; offscreen keeps the suite headless.
export QT_QPA_PLATFORM = offscreen

.PHONY: all build configure smoke check check-all lint-db lint-all \
        tidy qt-tidy install clean

all: build

# ccache when it is installed and nothing when it is not, so a clean rebuild or
# a branch switch is near-free without the build depending on it being there.
CCACHE_ARG := $(shell command -v $(CCACHE) >/dev/null 2>&1 \
	&& echo -DCMAKE_CXX_COMPILER_LAUNCHER=$(CCACHE))

configure:
	@$(CMAKE) -S . -B $(BUILD_DIR) -G $(GENERATOR) \
		-DCMAKE_BUILD_TYPE=$(BUILD_TYPE) \
		-DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
		$(CCACHE_ARG) \
		-DCMAKE_INSTALL_PREFIX=$(PREFIX)

build: configure
	@$(CMAKE) --build $(BUILD_DIR) -j$(JOBS)

# --parallel: the suites share nothing. Each takes a kernel-assigned port for
# its rclone child and writes into its own QTemporaryDir, so there is no
# RESOURCE_LOCK in tests/CMakeLists.txt and nothing to serialise.
smoke: build
	@$(CTEST) --test-dir $(BUILD_DIR) --output-on-failure --parallel $(JOBS)

# Both linters are clang front ends, and neither understands GCC's
# -mno-direct-extern-access -- which this build's compile commands carry. Fed
# the raw database they refuse the whole translation unit rather than warning
# and carrying on, so a target that scrubbed nothing would analyse a minority of
# the tree while `make check` still printed "passed".
#
# So the scrubbed database is built once, here, and both linters are pointed at
# it. Two targets each scrubbing their own copy is how they drift apart; one
# producer is what makes drifting apart impossible.
LINT_DB := $(BUILD_DIR)/lint

lint-db: build
	@set -eu; \
	mkdir -p "$(LINT_DB)"; \
	sed 's/ -mno-direct-extern-access//g' \
		"$(BUILD_DIR)/compile_commands.json" \
		> "$(LINT_DB)/compile_commands.json"

# A linter that reports success while skipping work is worse than no linter, so
# both of these fail the build on a finding rather than printing one into a log
# nobody reads. They are skipped quietly only when the tool is not installed.
#
# One file per process across every core. xargs still fails the build on a
# finding: it exits 123 when any child exits non-zero, so `make` stops exactly
# where a serial loop would have.
tidy: lint-db
	@set -eu; \
	if ! command -v "$(CLANG_TIDY)" >/dev/null 2>&1; then \
		echo "==> clang-tidy not installed, skipping"; \
		exit 0; \
	fi; \
	files=$$($(lint_files)); \
	if [ -z "$$files" ]; then \
		echo "==> clang-tidy: nothing changed"; \
		exit 0; \
	fi; \
	echo "==> clang-tidy ($$(printf '%s\n' "$$files" | wc -l) files, -j$(JOBS))"; \
	printf '%s\n' "$$files" | xargs -r -P$(JOBS) -n1 \
		"$(CLANG_TIDY)" -p "$(LINT_DB)" --quiet

qt-tidy: lint-db
	@set -eu; \
	if ! command -v "$(CLAZY)" >/dev/null 2>&1; then \
		echo "==> clazy-standalone not installed, skipping"; \
		exit 0; \
	fi; \
	files=$$($(lint_files)); \
	if [ -z "$$files" ]; then \
		echo "==> clazy: nothing changed"; \
		exit 0; \
	fi; \
	echo "==> clazy ($$(printf '%s\n' "$$files" | wc -l) files, -j$(JOBS))"; \
	printf '%s\n' "$$files" | xargs -r -P$(JOBS) -n1 \
		"$(CLAZY)" -p "$(LINT_DB)" -checks=$(CLAZY_CHECKS) --extra-arg=-Werror

# Both linters over the whole tree, whatever changed. The pre-commit entry
# point: `make check` looks at what you touched, this looks at everything.
lint-all:
	@$(MAKE) --no-print-directory LINT_SCOPE=all tidy qt-tidy

check: smoke tidy qt-tidy
	@echo "==> check passed"

check-all: smoke lint-all
	@echo "==> check-all passed"

install: build
	@$(CMAKE) --install $(BUILD_DIR)
	@echo "==> installed to $(PREFIX)"

clean:
	@rm -rf $(BUILD_DIR)
