// RUN: talos -O1 --execution-tier=bytecode %S/covergroup-transition-single-goto.sv -o %t
// RUN: %t | FileCheck %S/covergroup-transition-single-goto.sv
