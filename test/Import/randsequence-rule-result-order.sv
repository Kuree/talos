// RUN: talos -emit-talos %s | FileCheck %s

// IEEE 1800-2023 18.17.7: a rule reads the value of each production it uses
// with a return type through an implicit variable of the production's name.
// Slang creates those variables in pointer-hash order, which changes between
// runs; the import lists them by name.
// CHECK: talos.sv.symbol.variable @s{{[0-9]+}}.p1 <{{.*}}is_compiler_generated
// CHECK: talos.sv.symbol.variable @s{{[0-9]+}}.p2 <{{.*}}is_compiler_generated
// CHECK: talos.sv.symbol.variable @s{{[0-9]+}}.p3 <{{.*}}is_compiler_generated
// CHECK: talos.sv.symbol.variable @s{{[0-9]+}}.p4 <{{.*}}is_compiler_generated
// CHECK: talos.sv.symbol.variable @s{{[0-9]+}}.p5 <{{.*}}is_compiler_generated
// CHECK: talos.sv.symbol.variable @s{{[0-9]+}}.p6 <{{.*}}is_compiler_generated
// CHECK: talos.sv.symbol.variable @s{{[0-9]+}}.p7 <{{.*}}is_compiler_generated
// CHECK: talos.sv.symbol.variable @s{{[0-9]+}}.p8 <{{.*}}is_compiler_generated
// CHECK: talos.sv.symbol.variable @s{{[0-9]+}}.p9 <{{.*}}is_compiler_generated

module top;
  int total;
  initial
    randsequence (main)
      main : p7 p3 p9 p1 p5 p8 p2 p6 p4
        { total = p1 + p2 + p3 + p4 + p5 + p6 + p7 + p8 + p9; };
      int p1 : { return 1; };
      int p2 : { return 2; };
      int p3 : { return 3; };
      int p4 : { return 4; };
      int p5 : { return 5; };
      int p6 : { return 6; };
      int p7 : { return 7; };
      int p8 : { return 8; };
      int p9 : { return 9; };
    endsequence
endmodule
