// RUN: talos -O1 --execution-tier=bytecode %S/randomize-queue-two-reductions-empty.sv -o %t
// RUN: %t | FileCheck %S/randomize-queue-two-reductions-empty.sv
