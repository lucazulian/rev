# The image `make ci-linux` runs the Linux jobs of .github/workflows/ci.yml in: the runner's
# Ubuntu, with the packages those jobs install and the ones the runner already has. It holds
# no source: the Makefile mounts the repository at /src. Built from standard input, with no
# build context.
FROM ubuntu:24.04

RUN apt-get update && apt-get install -y \
        build-essential clang cmake curl git libssl-dev ninja-build python3

WORKDIR /src
