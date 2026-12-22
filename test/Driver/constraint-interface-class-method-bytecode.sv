// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/constraint-interface-class-method.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/constraint-interface-class-method.sv
