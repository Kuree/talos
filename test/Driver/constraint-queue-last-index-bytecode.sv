// RUN: talos -O1 --execution-tier=bytecode %S/constraint-queue-last-index.sv -o %t
// RUN: %t | FileCheck %S/constraint-queue-last-index.sv
