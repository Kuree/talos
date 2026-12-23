// RUN: talos -O1 --execution-tier=bytecode %S/sva-constant-operand-result.sv -o %t
// RUN: %t | FileCheck %S/sva-constant-operand-result.sv
