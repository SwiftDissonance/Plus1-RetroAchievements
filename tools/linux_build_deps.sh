#!/bin/bash
# What building the Linux setup needs from Ubuntu: the headers of what SDL3 loads at run time (X11, Wayland, sound, controllers).
set -euo pipefail
sudo apt-get update -qq
sudo apt-get install -y -qq cmake ninja-build xz-utils binutils libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev \
    libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev libgl-dev libegl-dev libgles-dev libdrm-dev libgbm-dev \
    libudev-dev libusb-1.0-0-dev libdbus-1-dev libibus-1.0-dev libpulse-dev libpipewire-0.3-dev libasound2-dev >/dev/null
