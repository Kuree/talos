// RUN: talos -O0 --execution-tier=bytecode %S/constraint-dist-real.sv -o %t
// RUN: %t | FileCheck %S/constraint-dist-real.sv
