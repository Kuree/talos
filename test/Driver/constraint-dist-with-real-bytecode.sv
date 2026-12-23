// RUN: talos -O1 --execution-tier=bytecode %S/constraint-dist-with-real.sv -o %t
// RUN: %t | FileCheck %S/constraint-dist-with-real.sv
