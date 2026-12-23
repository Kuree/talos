// RUN: talos -O1 --execution-tier=bytecode %S/constraint-query-unlisted-property.sv -o %t
// RUN: %t | FileCheck %S/constraint-query-unlisted-property.sv
