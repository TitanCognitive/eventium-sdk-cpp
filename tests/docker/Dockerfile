# Build and test environment for the Eventium C++ SDK.
#
# Copyright 2026 Titan Virtual Corp.
# SPDX-License-Identifier: Apache-2.0
#
# Two compilers on purpose. This SDK is a facade over the C library and is
# built with -Werror, so a diagnostic one toolchain emits and the other does
# not is exactly the portability problem a single-compiler build hides until
# a user reports it. GCC 13 and Clang 18 both carry <expected>, which is what
# lets the C++23 path be exercised rather than only compiled around.
#
# Why a container rather than the host: the network tests need a reachable
# loopback interface, and on a WSL2 instance with networkingMode=mirrored all
# of 127.0.0.0/8 is handed to the Windows host. A container has its own
# network namespace, where loopback behaves normally -- so the tests run as
# written, with no environment override and no security control relaxed.

FROM ubuntu:24.04

RUN apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        ca-certificates \
        clang \
        cmake \
        g++ \
        gcc \
        libc6-dev \
        libcurl4-openssl-dev \
        libstdc++-13-dev \
        make \
        pkg-config \
        python3 \
        valgrind \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /build

CMD ["/bin/bash"]
