// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/constraint-container-through-null-handle.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/constraint-container-through-null-handle.sv
