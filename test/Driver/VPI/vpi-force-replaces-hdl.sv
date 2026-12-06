// RUN: timeout 60 %target_clang %target_pic -c %S/Inputs/vpi-force-replaces-hdl.c -I%resource_dir/include -o %t.o
// RUN: timeout 600 talos --vpi=full --native-scheduler=generic %s %t.o -o %t.exe
// RUN: timeout 60 %t.exe

module top;
  logic [7:0] rhs = 8'h12;
  logic [7:0] whole_var;
  wire [7:0] whole_net = 8'h34;
  wire [7:0] selected_net = 8'h56;
  wire [3:0] part = selected_net[5:2];
  wire [7:0] words [0:1];
  assign words[0] = 8'h78;
  assign words[1] = 8'h9a;

  import "DPI-C" context function int override_from_vpi(input int release_only);

  initial begin
    automatic bit passed = 1;
    force whole_var = rhs;
    force whole_net = rhs;
    force selected_net = rhs;
    force words[0] = rhs;
    force words[1] = rhs;
    #1;
    if ({whole_var, whole_net, selected_net, words[1], words[0]} !== 40'h1212121212)
      $fatal(1, "initial HDL forces did not take effect");

    if (!override_from_vpi(0)) $fatal(1, "VPI force rejected");
    rhs = 8'h80;
    #1;
    if ({whole_var, whole_net, selected_net, words[1], words[0]} !== 40'ha5b68dd780) begin
      $display("after force and RHS change: variable=%h net=%h selected=%h word=%h other_word=%h",
               whole_var, whole_net, selected_net, words[1], words[0]);
      passed = 0;
    end

    force whole_var = rhs;
    force whole_net = rhs;
    force selected_net = rhs;
    force words[0] = rhs;
    force words[1] = rhs;
    #1;
    if (!override_from_vpi(1)) $fatal(1, "VPI release rejected");
    rhs = 8'hff;
    #1;
    if ({whole_var, whole_net, selected_net, words[1], words[0]} !== 40'h8034d69aff) begin
      $display("after release and RHS change: variable=%h net=%h selected=%h word=%h other_word=%h",
               whole_var, whole_net, selected_net, words[1], words[0]);
      passed = 0;
    end
    if (!passed) $fatal(1, "VPI did not replace or release the HDL force");
    $finish;
  end
endmodule
