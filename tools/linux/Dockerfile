# The Linux build and headless image: the pinned toolchain (cmake/settings/tools.cmake)
# installed by tools/linux/toolchain.sh, with the client's headers.
#
#   docker build -t scfa-linux:22.04 -f tools/linux/Dockerfile .
FROM ubuntu:22.04@sha256:f8094bc50f643efc04935a4bc01e4050c7e117cfaefc6653c8215aa876f7762f
COPY tools/linux/toolchain.sh /tmp/scfa/tools/linux/
COPY cmake/settings/tools.cmake /tmp/scfa/cmake/settings/
RUN bash /tmp/scfa/tools/linux/toolchain.sh --client && rm -rf /var/lib/apt/lists/* /tmp/*
WORKDIR /home/dev/faf
