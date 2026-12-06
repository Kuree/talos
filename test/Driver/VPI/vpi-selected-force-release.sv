// RUN: timeout 60 %target_clang %target_pic -c %S/Inputs/vpi-selected-force-release.c -I%resource_dir/include -o %t.o
// RUN: timeout 600 talos --vpi=full --native-scheduler=generic %s %t.o -o %t.exe
// RUN: timeout 60 %t.exe

// Constant bit and part selects of vector nets and words of net arrays
// follow the procedural force/release rules (IEEE 1800-2023
// lrm-2023.txt:16466-16468,73601-73603,73617-73618).
module top;
  logic [7:0] drive = 8'h80;
  wire [7:0] driven = drive;
  wire [3:0] slice;
  assign slice = driven[5:2];
  logic [7:0] word_drive [0:1] = '{8'h40, 8'h41};
  wire [7:0] words [0:1];
  assign words[0] = word_drive[0];
  assign words[1] = word_drive[1];
  import "DPI-C" context function int force_selected();
  import "DPI-C" context function int release_selected(input int bit_only);

  int net_changes = 0;
  int word_changes = 0;
  always @(driven) if ($time > 0) net_changes++;
  always @(words[1]) if ($time > 0) word_changes++;

  initial begin
    #1;
    if (!force_selected()) $fatal(1, "force rejected");
    #1;
    if (driven !== 8'hbd || slice !== 4'hf ||
        words[0] !== 8'h40 || words[1] !== 8'ha3)
      $fatal(1, "selected forces did not take effect");
    drive = 8'h42;
    word_drive[0] = 8'h42;
    word_drive[1] = 8'h52;
    #1;
    if (driven !== 8'h7f || words[0] !== 8'h42 || words[1] !== 8'ha3)
      $fatal(1, "writes did not preserve the forced spans");
    if (!release_selected(0)) $fatal(1, "part or word release failed");
    #1;
    if (driven !== 8'h43 || words[1] !== 8'h52)
      $fatal(1, "part or word release restored the wrong driver bits");
    if (!release_selected(1)) $fatal(1, "bit release failed");
    #1 word_drive[1] = 8'h53;
    #1;
    if (driven !== 8'h42 || words[1] !== 8'h53 ||
        net_changes != 4 || word_changes != 3)
      $fatal(1, "released spans or wakeups are wrong");
    $finish;
  end
endmodule
