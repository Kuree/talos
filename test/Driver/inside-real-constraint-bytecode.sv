// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/inside-real-constraint.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/inside-real-constraint.sv
