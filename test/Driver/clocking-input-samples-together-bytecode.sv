// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/clocking-input-samples-together.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/clocking-input-samples-together.sv
