// RUN: talos -O1 --execution-tier=bytecode %S/ref-port-element.sv -o %t
// RUN: %t | FileCheck %S/ref-port-element.sv
