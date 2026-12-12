// RUN: %target_clang %target_pic -c %S/Inputs/net-alias-compiled-loop.c -I%resource_dir/include -o %t.o
// RUN: talos -O3 --vpi=full --native-scheduler=generic %S/vpi-net-alias-compiled-loop.sv %t.o -o %t.exe
// RUN: %t.exe +watch | FileCheck %S/vpi-net-alias-compiled-loop.sv --match-full-lines

// The generic scheduler keeps a watched process in native code, which
// publishes the two names of a net one after the other. The callbacks wait for
// both, so a callback that writes one name does not lose the change of the
// other (IEEE 1800-2023 38.36.1, cbValueChange).
