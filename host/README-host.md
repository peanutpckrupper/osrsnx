# osrsnx host harness

osrsnx built for aarch64 Linux and run under qemu-aarch64, with the real OSRS
engine, osrsnx's loader, bionic shims and JNI layer, and libnx/kaiHEN calls
mapped to Linux (compat/compat.c). GL and EGL answer like an ES 3.2 driver
but draw nothing (compat/glstubs.c, gen/glstubs_gen.c), so the engine's CPU
side runs as on the console, under gdb if needed.

Build (Ubuntu/WSL: gcc-aarch64-linux-gnu, qemu-user, gdb-multiarch):
  bash host/build.sh
It expects osrsnx's src/ and include/ copied into host/src and host/include,
and zlib built for aarch64 into host/zlib (configure --static).

Run (the APKs in /switch/osrsnx/; the log is /switch/osrsnx/log.txt):
  OSRSNX_HOST_SECONDS=30 qemu-aarch64 -L /usr/aarch64-linux-gnu ./osrsnx-host
  OSRSNX_HOST_POISON=1   fill small heap blocks and thread stacks with junk
  qemu-aarch64 -g 1234 ... then gdb-multiarch: target remote :1234
