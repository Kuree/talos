// RUN: talos --vpi=full --execution-tier=bytecode -O1 %S/vpi-assertion-action-locals.sv -o %t
// RUN: %t | FileCheck %S/vpi-assertion-action-locals.sv
