// RUN: %target_clang %target_pic -c %S/Inputs/vpi-put-value-array.c -I%resource_dir/include -o %t.o
// RUN: talos --execution-tier=native --vpi=full -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 38.35, lrm-2023.txt:73737–73747,73779–73878,73896–73897.
module top;
  int matrix[2:-1][3:5] = '{'{0, 0, 0}, '{0, 0, 0}, '{0, 0, 0}, '{6, 7, 8}};
  int dynamic_values[] = new[2];
  shortint shorts[2];
  longint longs[2];
  real numbers[2];
  shortreal small_numbers[2];
  time times[2];
  logic [33:0] vectors[2];
  bit [8:0] raw2[2];
  logic [8:0] raw4[2];
  bit [8:0] raw4_as_two[2];
  logic [3:0] drive0 = 1;
  logic [3:0] drive1 = 2;
  wire [3:0] driven[2];
  assign driven[0] = drive0;
  assign driven[1] = drive1;
  wire [3:0] with_switch[2];
  wire switch_source = 1'b1;
  assign with_switch[0] = 4'h6;
  assign with_switch[1][3:1] = 3'b010;
  tran (with_switch[1][0], switch_source);
  int quiet[2] = '{0, 0};
  int wakes = 0;
  always @(quiet[0]) ++wakes;

  import "DPI-C" context function int put_array_formats();
  import "DPI-C" context function int put_array_errors();
  import "DPI-C" context function int put_array_nets();
  import "DPI-C" context function int put_array_with_switch();
  import "DPI-C" context function int put_array_quiet(input int suppress, fill);
  import "DPI-C" context function int watch_array_element();
  import "DPI-C" context function int array_element_changes();

  initial begin
    int initial_wakes;
    #1;
    dynamic_values[0] = 14;
    dynamic_values[1] = 15;
    if (!put_array_formats() || !put_array_errors() || !put_array_nets())
      $fatal(1, "array puts failed");
    if (!put_array_with_switch() || with_switch[0] !== 4'h6 ||
        with_switch[1] !== 4'h5)
      $fatal(1, "a rejected net section changed an earlier element");
    if (matrix[1][3] !== 0 || matrix[1][4] !== 10 || matrix[1][5] !== 20 ||
        matrix[0][3] !== 30 || matrix[0][4] !== 40 || matrix[0][5] !== 50 ||
        matrix[-1][3] !== 6 || matrix[-1][4] !== 7 || matrix[-1][5] !== 8 ||
        dynamic_values.size() != 2 || dynamic_values[0] !== 14 ||
        dynamic_values[1] !== 15)
      $fatal(1, "incorrect multidimensional slice");
    if (shorts[0] !== -42 || shorts[1] !== 32767 ||
        longs[0] !== -64'sh100000002 || longs[1] !== 64'h123456789abcdef ||
        numbers[0] != 1.5 || numbers[1] != -0.25 ||
        small_numbers[0] != 2.25 || small_numbers[1] != -1.5 ||
        times[0] !== 64'h123456789abcdef0 || times[1] !== 64'h100000007)
      $fatal(1, "incorrect scalar layouts");
    if (vectors[0] !== 34'h3deadbeex || vectors[1] !== 34'h1cafef00z ||
        raw2[0] !== 9'h1a5 || raw2[1] !== 9'h05a ||
        raw4[0] !== 9'b1100000zx || raw4[1] !== 9'bzz1010101 ||
        raw4_as_two[0] !== 9'h181 || raw4_as_two[1] !== 9'h055)
      $fatal(1, "incorrect bit layouts");
    if (driven[0] !== 10 || driven[1] !== 11)
      $fatal(1, "net deposits did not take effect");
    drive0 = 3;
    initial_wakes = wakes;
    if (!watch_array_element())
      $fatal(1, "could not watch the array element");
    if (!put_array_quiet(1, 17) || quiet[0] !== 17 || quiet[1] !== 17)
      $fatal(1, "suppressed put did not update the array");
    #1;
    if (driven[0] !== 3 || driven[1] !== 11)
      $fatal(1, "a driver change released the wrong element");
    if (wakes != initial_wakes || array_element_changes() != 0)
      $fatal(1, "suppressed put woke fanout");
    // Returning to the original value is still a change from the quiet put.
    if (!put_array_quiet(0, 0))
      $fatal(1, "notifying put failed");
    #1;
    if (wakes != initial_wakes + 1 || array_element_changes() != 1 ||
        quiet[0] !== 0 || quiet[1] !== 0)
      $fatal(1, "notifying put did not wake fanout");
    // The immediate put respects a force (lrm-2023.txt:73566–73574,
    // 73601–73618,73876–73881).
    force driven[0] = 4'hd;
    if (!put_array_nets() || driven[0] !== 4'hd || driven[1] !== 11)
      $fatal(1, "array put changed a forced element");
    release driven[0];
    if (driven[0] !== 3)
      $fatal(1, "release did not restore the driver");
    $display("bulk array puts passed");
    $finish;
  end
endmodule

// CHECK: bulk array puts passed
