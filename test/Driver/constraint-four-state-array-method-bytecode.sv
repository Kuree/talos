// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/constraint-four-state-array-method.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/constraint-four-state-array-method.sv
