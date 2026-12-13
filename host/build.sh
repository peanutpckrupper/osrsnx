#!/bin/bash
# osrsnx host harness build
set -e
cd "$(dirname "$(readlink -f "$0")")"
mkdir -p obj
CF="-O1 -g -fno-omit-frame-pointer -DOSRSNX_HOST -D_GNU_SOURCE -Iinclude -Isrc -Icompat/include -Izlib/include"
for f in src/*.c compat/*.c gen/glstubs_gen.c; do
  o=obj/$(basename $f .c).o
  [ $o -nt $f ] && [ $o -nt compat/include/switch.h ] || aarch64-linux-gnu-gcc -c $CF $f -o $o
done
aarch64-linux-gnu-gcc -c src/trace_tramp.s -o obj/trace_tramp.o
W=abort,svcBreak,diagAbortWithResult,exit,_exit,__assert_func,pthread_create,fopen,open,mkdir,stat,unlink,remove,rename,opendir,rmdir
aarch64-linux-gnu-gcc -no-pie -o osrsnx-host obj/tlspad.o $(ls obj/*.o | grep -v tlspad) -Lzlib/lib -lz -lm -lpthread \
  -Wl,--defsym=__start__=__executable_start -Wl,--wrap=${W//,/,--wrap=}
echo built
