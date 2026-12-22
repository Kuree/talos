// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/random-foreach-inline-iterator.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/random-foreach-inline-iterator.sv
// REQUIRES: compiled-sampler
