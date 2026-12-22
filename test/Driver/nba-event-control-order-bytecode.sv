// RUN: talos -O1 --execution-tier=bytecode %S/nba-event-control-order.sv -o %t
// RUN: %t | FileCheck %S/nba-event-control-order.sv
