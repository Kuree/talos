// RUN: talos -O0 --execution-tier=bytecode %S/sva-action-control-end.sv -o %t
// RUN: %t | FileCheck %S/sva-action-control-end.sv
