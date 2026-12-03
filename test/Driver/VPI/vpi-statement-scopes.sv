// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.StatementScopes
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir TALOS_TEST_VPI=full %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.StatementScopes
// RUN: talos --std=1800-2023 --top=top --vpi=read -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=read opt-level=0' -o %t.imported.mlir
// RUN: env TALOS_TEST_INPUT=%t.imported.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.StatementScopes

int unit_sink;
task unit_work();
  begin : unit_block
    begin : unit_inner
      unit_sink = 1;
    end
  end
endtask

package top;
  int package_sink;
  task package_work();
    begin : package_block
      package_sink = 1;
    end
  endtask
endpackage

module top;
  int sink;
  initial begin : outer
    begin
      begin : nested
        static int accessible = 2;
        sink = accessible;
      end
    end
    begin
      static int local_count = 3;
      begin : in_unnamed
        sink = local_count;
      end
    end
    labeled: assert (1) begin : action
      sink = 9;
    end
  end
  initial fork : named_fork
    sink = 4;
  join_any
  initial fork
    sink = 5;
  join_none

  task worker();
    begin : in_task
      sink = 6;
    end
  endtask

  if (1) begin : left
    initial begin : \same.dot
      begin : \end
        sink = 7;
      end
    end
  end
  if (1) begin : right
    initial begin : \same.dot
      begin : nested_right
        sink = 8;
      end
    end
  end
  initial begin
    worker();
    $unit::unit_work();
    top::package_work();
  end
endmodule
