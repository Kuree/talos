// RUN: talos -O1 --execution-tier=bytecode %S/sva-cover-pending-antecedent.sv -o %t
// RUN: %t | FileCheck %S/sva-cover-pending-antecedent.sv
