// RUN: talos -O0 --execution-tier=bytecode %S/inside-handles.sv -o %t
// RUN: %t | FileCheck %S/inside-handles.sv
