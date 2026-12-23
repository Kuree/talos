// RUN: talos -O1 --execution-tier=bytecode %S/sva-nested-implication-first-match.sv -o %t
// RUN: %t | FileCheck %S/sva-nested-implication-first-match.sv
