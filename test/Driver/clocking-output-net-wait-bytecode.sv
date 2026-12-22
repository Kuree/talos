// RUN: talos -O1 --execution-tier=bytecode %S/clocking-output-net-wait.sv -o %t
// RUN: %t | FileCheck %S/clocking-output-net-wait.sv
