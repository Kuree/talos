// RUN: talos -O1 --execution-tier=bytecode %S/sva-pending-next-tick.sv -o %t
// RUN: %t | FileCheck %S/sva-pending-next-tick.sv
