// RUN: talos -O1 --execution-tier=bytecode %S/constraint-conditional-null-arm.sv -o %t
// RUN: %t | FileCheck %S/constraint-conditional-null-arm.sv
