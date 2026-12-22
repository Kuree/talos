// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/random-foreach-state-array.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/random-foreach-state-array.sv
// REQUIRES: compiled-sampler
