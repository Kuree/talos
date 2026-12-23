// RUN: talos -O1 --execution-tier=bytecode %S/wait-order-suspended.sv -o %t
// RUN: %t | FileCheck %S/wait-order-suspended.sv
