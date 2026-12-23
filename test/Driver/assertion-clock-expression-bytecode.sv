// RUN: talos -O1 --execution-tier=bytecode %S/assertion-clock-expression.sv -o %t
// RUN: %t | FileCheck %S/assertion-clock-expression.sv
