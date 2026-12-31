// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/random-state-membership.sv -o %t/bytecode
// RUN: not --status=19 %t/bytecode 2> %t/errors | FileCheck %S/random-state-membership.sv
// RUN: FileCheck %S/random-state-membership.sv --check-prefix=ERROR --implicit-check-not=error: < %t/errors
// REQUIRES: compiled-sampler
