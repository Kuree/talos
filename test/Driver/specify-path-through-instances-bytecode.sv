// RUN: talos -O1 --execution-tier=bytecode %S/specify-path-through-instances.sv -o %t
// RUN: %t | FileCheck %S/specify-path-through-instances.sv
