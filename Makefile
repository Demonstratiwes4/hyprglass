# Build entry point for hyprpm (it runs `make` in the plugin repo root).
# Builds the Hyprland plugin plugin/src/main.cpp into ./hyprglass.so against the
# Hyprland headers that pkg-config finds (the installed Hyprland must be the same version).
CXX ?= g++
PKG ?= pkg-config
SRC := plugin/src/main.cpp
OUT := hyprglass.so

CXXFLAGS += -std=c++23 -fPIC -O2 -Wall
HYPR_CFLAGS := $(shell $(PKG) --cflags hyprland)

all: $(OUT)

$(OUT): $(SRC)
	$(CXX) $(CXXFLAGS) $(HYPR_CFLAGS) -shared -o $@ $(SRC)

clean:
	rm -f $(OUT)

.PHONY: all clean
