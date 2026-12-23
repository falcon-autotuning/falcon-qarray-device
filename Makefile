.DEFAULT_GOAL := help

.PHONY: help configure build test test-integration \
        examples plot plot-open install clean clean-all clean-plots \
        venv-setup vcpkg-bootstrap

# ============================================================
# Configuration
# ============================================================

VENV_DIR ?= $(CURDIR)/venv

# Default compiler for all targets.
# Note: Clang (e.g., PRESET=linux-clang-release) works for everything except the examples.
PRESET ?= linux-gcc-release

# Visualization examples require GCC on Linux.
EXAMPLE_PRESET ?= linux-gcc-release

CMAKE_BUILD_DIR = build/$(PRESET)
EXAMPLE_BUILD_DIR = build/$(EXAMPLE_PRESET)

INSTALL_PREFIX ?= /opt/falcon

PLOT_DIR ?= $(CURDIR)/plots

VCPKG_TRIPLET ?= x64-linux-dynamic

PLPLOT_LIB_DIR = \
	$(CURDIR)/vcpkg_installed/$(VCPKG_TRIPLET)/share/plplot/data

# ============================================================
# Help
# ============================================================

help: ## Show available commands
	@echo "Falcon QArray Device Build System"
	@echo "================================"
	@echo ""
	@echo "Usage: make <target> [PRESET=...]"
	@echo ""
	@awk 'BEGIN {FS = ":.*## "}; \
		/^[a-zA-Z0-9_-]+:.*## / { \
			printf "  %-22s %s\n", $$1, $$2 \
		}' $(MAKEFILE_LIST)
	@echo ""
	@echo "Default preset: $(PRESET)"
	@echo "Example preset: $(EXAMPLE_PRESET)"
	@echo "Note: Clang presets work for all targets except 'examples' (and 'plot'/'plot-open')."
	@echo ""
	@echo "Available CMake presets:"
	@cmake --list-presets

# ============================================================
# Python environment
# ============================================================

venv-setup: ## Create Python 3.12 environment and install dependencies
	@if [ ! -f "$(VENV_DIR)/bin/python" ]; then \
		echo "Creating Python environment at $(VENV_DIR)..."; \
		uv venv --python 3.12 --clear "$(VENV_DIR)"; \
		uv pip install \
			--python "$(VENV_DIR)/bin/python" \
			--no-cache \
			-r requirements.txt; \
	else \
		echo "Python environment already exists: $(VENV_DIR)"; \
	fi

# ============================================================
# vcpkg
# ============================================================

vcpkg-bootstrap: venv-setup ## Bootstrap vcpkg dependencies
	@echo "Bootstrapping vcpkg..."
	cmake -P cmake/bootstrap/bootstrap-vcpkg.cmake

# ============================================================
# Normal builds
# ============================================================

configure: vcpkg-bootstrap ## Configure the selected CMake preset
	@echo "Configuring $(PRESET)..."
	cmake --preset "$(PRESET)"

build: configure ## Build the library and plugin
	@echo "Building $(PRESET)..."
	cmake --build --preset "$(PRESET)"

# ============================================================
# Tests
# ============================================================

test: vcpkg-bootstrap ## Run numerical and device tests
	@echo "Configuring unit tests..."
	cmake --preset "$(PRESET)" \
		-DBUILD_TESTS=ON \
		-DBUILD_INTEGRATION_TESTS=OFF
	cmake --build --preset "$(PRESET)" \
		--target falcon-qarray-device_tests
	@echo "Running unit tests..."
	ctest --preset "$(PRESET)" \
		--output-on-failure \
		-R "^(Device|CarrierPolarity)"

test-integration: vcpkg-bootstrap ## Run full tests including Instrument Script Server
	@echo "Configuring integration tests..."
	cmake --preset "$(PRESET)" \
		-DBUILD_TESTS=ON \
		-DBUILD_INTEGRATION_TESTS=ON \
		-DBUILD_PLUGINS=ON
	cmake --build --preset "$(PRESET)"
	@echo "Running all tests..."
	ctest --preset "$(PRESET)" \
		--output-on-failure -R qarray-instrument-test

# ============================================================
# Visualization examples
# ============================================================

examples: vcpkg-bootstrap ## Build visualization examples with GCC
	@echo "Configuring visualization examples..."
	@echo "Compiler preset: $(EXAMPLE_PRESET)"
	cmake --preset "$(EXAMPLE_PRESET)" \
		-DBUILD_EXAMPLES=ON \
		-DBUILD_TESTS=OFF
	cmake --build --preset "$(EXAMPLE_PRESET)" \
		--target qarray-visualize

plot: examples ## Generate electron/hole charge stability SVG plots
	@echo "Generating plots..."
	@mkdir -p "$(PLOT_DIR)"
	PLPLOT_LIB="$(PLPLOT_LIB_DIR)" \
	FALCON_QARRAY_PYTHON_PATH="$(CURDIR)/src" \
	FALCON_QARRAY_VENV_SITE_PACKAGES="$(VENV_DIR)/lib/python3.12/site-packages" \
	"$(EXAMPLE_BUILD_DIR)/examples/qarray-visualize" \
	"$(PLOT_DIR)"
	@echo ""
	@echo "Plots generated in:"
	@echo "  $(PLOT_DIR)"

plot-open: plot ## Generate plots and open them in the default SVG viewer
	@command -v xdg-open >/dev/null 2>&1 || { \
		echo "xdg-open is not available"; \
		exit 1; \
	}
	@xdg-open "$(PLOT_DIR)/electrons_positive/stability_diagram.svg"

# ============================================================
# Installation
# ============================================================

install: build ## Install library and plugin
	@echo "Installing to $(INSTALL_PREFIX)..."
	cmake --install "$(CMAKE_BUILD_DIR)" \
		--prefix "$(INSTALL_PREFIX)"

# ============================================================
# Cleanup
# ============================================================

clean: ## Remove CMake build directories
	@echo "Removing build artifacts..."
	rm -rf build
	@echo "Build artifacts removed."

clean-all: ## Remove build artifacts and vcpkg installations
	@echo "Removing all generated dependencies and build artifacts..."
	rm -rf build vcpkg_installed
	@echo "Cleanup complete."

clean-plots: ## Remove generated visualization files
	rm -rf "$(PLOT_DIR)"
	@echo "Plots removed."
