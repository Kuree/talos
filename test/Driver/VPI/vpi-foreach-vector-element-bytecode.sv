// RUN: talos --vpi=full --execution-tier=bytecode -O1 %S/vpi-foreach-vector-element.sv -o %t
// RUN: %t | FileCheck %S/vpi-foreach-vector-element.sv
