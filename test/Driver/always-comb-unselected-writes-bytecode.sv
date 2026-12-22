// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/always-comb-unselected-writes.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/always-comb-unselected-writes.sv
