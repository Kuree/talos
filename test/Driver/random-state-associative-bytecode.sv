// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/random-state-associative.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/random-state-associative.sv
// REQUIRES: compiled-sampler
