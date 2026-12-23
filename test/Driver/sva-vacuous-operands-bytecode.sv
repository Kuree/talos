// RUN: talos -O1 --execution-tier=bytecode %S/sva-vacuous-operands.sv -o %t
// RUN: %t | FileCheck %S/sva-vacuous-operands.sv
