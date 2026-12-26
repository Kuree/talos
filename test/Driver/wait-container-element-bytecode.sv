// RUN: talos -O1 --execution-tier=bytecode %S/wait-container-element.sv -o %t
// RUN: %t | FileCheck %S/wait-container-element.sv
