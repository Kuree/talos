// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/constraint-method-reads-array.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/constraint-method-reads-array.sv
