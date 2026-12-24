// REQUIRES: compiled-sampler, system-linux
// RUN: ulimit -v 4000000 && env MALLOC_ARENA_MAX=2 talos -O0 --execution-tier=bytecode %S/constraint-random-reals.sv -o %t
// RUN: %t | FileCheck %S/constraint-random-reals.sv
