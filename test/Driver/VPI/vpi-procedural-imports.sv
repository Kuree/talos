// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ProceduralImports
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir TALOS_TEST_VPI=full %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ProceduralImports
// RUN: talos --std=1800-2023 --top=top --vpi=read -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=read opt-level=0' -o %t.imported.mlir
// RUN: env TALOS_TEST_INPUT=%t.imported.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ProceduralImports

package ancestor;
  int inherited_value = 11;
  int unused_value = 12;
endpackage

package first_origin;
  int same = 21;
  typedef enum int { READY = 22 } state_t;
endpackage

package second_origin;
  int same = 31;
endpackage

package fork_origin;
  int named_value = 41;
  int unnamed_value = 42;
endpackage

module top;
  int sink;
  initial begin : outer
    import ancestor::inherited_value, ancestor::unused_value;
    begin
      import first_origin::*;
      sink = same + READY + inherited_value;
    end
    begin
      import second_origin::same;
      sink = same;
    end
    fork : named_fork
      import fork_origin::*;
      sink = named_value;
    join
    fork
      import fork_origin::unnamed_value;
      sink = unnamed_value;
    join
    begin
      sink = first_origin::same;
    end
  end
endmodule
