// RUN: talos -O1 --execution-tier=bytecode %S/condition-handle-truth.sv -o %t
// RUN: %t | FileCheck %S/condition-handle-truth.sv
