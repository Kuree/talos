// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/constraint-static-method-through-handle.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/constraint-static-method-through-handle.sv
