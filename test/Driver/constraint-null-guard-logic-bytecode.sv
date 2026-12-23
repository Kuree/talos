// RUN: talos -O0 --execution-tier=bytecode %S/constraint-null-guard-logic.sv -o %t
// RUN: %t | FileCheck %S/constraint-null-guard-logic.sv
