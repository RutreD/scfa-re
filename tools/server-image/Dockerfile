# The dedicated server's image: one game per container, not root, with nothing but the program.
# The build context is the folder holding a built `server` (cmake --preset linux-clang-x64-release).
# Game data is mounted read-only and the output folder writable; docs/reference/SWITCHES.md has the command.
FROM ubuntu:26.04@sha256:a8417def3fc37c2d8cf513fe69ef871d415a45a27847779fae461c5047710edd
RUN useradd --uid 10001 --no-create-home --shell /usr/sbin/nologin faf
COPY server /opt/faf/server
USER 10001
WORKDIR /opt/faf
ENTRYPOINT ["/opt/faf/server"]
