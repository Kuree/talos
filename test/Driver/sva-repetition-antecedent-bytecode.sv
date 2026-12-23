// RUN: talos -O1 --execution-tier=bytecode %S/sva-repetition-antecedent.sv -o %t
// RUN: %t | FileCheck %S/sva-repetition-antecedent.sv
