// RUN: talos -O1 --execution-tier=bytecode %S/disable-iff-pulse-before-finish.sv -o %t
// RUN: %t | FileCheck %S/disable-iff-pulse-before-finish.sv
