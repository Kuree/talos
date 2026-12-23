// RUN: talos -O0 --execution-tier=bytecode %S/sva-nested-negation.sv -o %t
// RUN: %t | FileCheck %S/sva-nested-negation.sv
