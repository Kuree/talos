// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim --mlir-print-debuginfo %s -o %t.mlir
// RUN: env TALOS_TEST_INPUT=%t.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.Attributes
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim --mlir-print-debuginfo %s -o %t.opt.mlir
// RUN: env TALOS_TEST_INPUT=%t.opt.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.Attributes

(* common=11, real_mark=2.5, short_mark=shortreal'(0.75),
   text_mark=string'("hello"), empty_mark=string'("") *)
module leaf((* port_decl=13 *) input logic pad);
  (* net_mark=3 *) wire other = pad;
  logic result;
  initial result = pad + (* operator_mark=23, operator_flag *) (1'b0 ^ (* inner_mark=31 *) pad);
endmodule

module top;
  (* flag, wide=65'h10000000000000001, quad=4'sb1x01, \dotted.name =8 *)
  logic go;
  (* flag, last=1, last=2 *) logic another;
  (* common=22 *) leaf instance_name((* port_conn=17 *) .pad(go));
  leaf copy_name(.pad(go));
  sequence tagged_match;
    int slot;
    (go ^ (* match_mark=19 *) 1'b0, slot = 1);
  endsequence
  sequence tagged_variable;
    int slot;
    (go, slot = 1);
  endsequence
  (* on_process=5 *) initial begin
    (* on_assignment=4 *) go = 1;
    another = 0;
  end
endmodule
