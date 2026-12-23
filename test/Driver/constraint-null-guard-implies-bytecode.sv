// RUN: talos -O1 --execution-tier=bytecode %S/constraint-null-guard-implies.sv -o %t
// RUN: %t | FileCheck %S/constraint-null-guard-implies.sv
