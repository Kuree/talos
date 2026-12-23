// The bytecode twin of managed-chunk-memory-reuse.sv.
// REQUIRES: system-linux
// RUN: talos -O1 --execution-tier=bytecode %S/managed-chunk-memory-reuse.sv -o %t
// RUN: ulimit -v 500000 && %t | FileCheck %S/managed-chunk-memory-reuse.sv
