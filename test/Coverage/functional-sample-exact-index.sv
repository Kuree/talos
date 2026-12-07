// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto --coverage=functional %s -o %t
// RUN: not %t --coverage-output=%t.obcov 2>&1 | FileCheck %s --check-prefix=ERROR --implicit-check-not=ERROR:
// RUN: talos-cov report --format=text %t.obcov | FileCheck %s --check-prefix=REPORT

// IEEE 1800-2023 19.5 (lrm-2023.txt:38311–38321, 38626–38627, 39003–39008) counts
// overlapping bins independently. A false iff prevents a bin increment,
// and the defined value still does not fall into the default bin.
module top;
  typedef logic [129:0] sample_t;
  localparam sample_t WIDE = (130'd1 << 128) | 130'd5;

  covergroup CG with function sample(sample_t value, bit enabled);
    option.per_instance = 1;
    cp: coverpoint value {
      bins exact_wide = {WIDE};
      bins range_wide = {[WIDE:WIDE + 130'd2]};
      bins guarded = {130'd7} iff (enabled);
      bins unused = {130'd9};
      bins exact_short = {130'd3};
      wildcard bins wildcard_tail = {130'b110?};
      illegal_bins forbidden = {130'd42} iff (enabled);
      ignore_bins ignored = {130'd0};
      bins fallback = default;
    }
  endgroup

  covergroup InlineKeys with function sample(bit [7:0] two, logic [7:0] four);
    option.per_instance = 1;
    small_two: coverpoint two {
      bins two_exact = {8'h80};
      bins two_range = {[8'h80:8'h82]};
      bins two_zero = {8'h00};
      bins two_unused = {8'h01};
      bins two_high = {8'hff};
      bins two_default = default;
    }
    small_four: coverpoint four {
      bins four_exact = {8'h80};
      bins four_range = {[8'h80:8'h82]};
      bins four_unknown_neighbors = {8'h81, 8'h89};
      bins four_high = {8'hff};
      bins four_zero = {8'h00};
      bins four_default = default;
    }
  endgroup

  CG cov;
  InlineKeys inline_cov;
  initial begin
    cov = new;
    cov.sample(WIDE, 1);
    cov.sample(WIDE, 1);
    cov.sample(WIDE + 130'd2, 1);
    cov.sample(130'd3, 1);
    cov.sample(130'd7, 0);
    cov.sample(130'd7, 1);
    cov.sample(130'b1100, 1);
    cov.sample(130'b1101, 1);
    cov.sample('x, 1);
    cov.sample(130'd8, 1);
    cov.sample(130'd0, 1);
    inline_cov = new;
    inline_cov.sample(8'h80, 8'h80);
    inline_cov.sample(8'h80, 8'h80);
    inline_cov.sample(8'h82, 8'h82);
    inline_cov.sample(8'h00, 8'b1000x001);
    inline_cov.sample(8'hff, 8'hff);
    inline_cov.sample(8'h04, 8'b1000z001);
    inline_cov.sample(8'h04, 'x);

    cov.sample(130'd42, 0);
    cov.sample(130'd42, 1);
    $finish;
  end
endmodule

// ERROR: ERROR: functional coverage illegal bin 'top.CG.cp.forbidden' sampled at simulation time 0
// REPORT-DAG: coverpoint cp: 5/6
// REPORT-DAG: bin exact_wide: 2 [covered]
// REPORT-DAG: bin range_wide: 3 [covered]
// REPORT-DAG: bin guarded: 1 [covered]
// REPORT-DAG: bin unused: 0 [uncovered]
// REPORT-DAG: bin exact_short: 1 [covered]
// REPORT-DAG: bin wildcard_tail: 2 [covered] {wildcard}
// REPORT-DAG: bin forbidden: 0 [excluded] {illegal}
// REPORT-DAG: bin ignored: 0 [excluded] {ignore}
// REPORT-DAG: bin fallback: 2 [excluded] {default}

// REPORT-DAG: coverpoint small_two: 4/5
// REPORT-DAG: bin two_exact: 2 [covered]
// REPORT-DAG: bin two_range: 3 [covered]
// REPORT-DAG: bin two_zero: 1 [covered]
// REPORT-DAG: bin two_unused: 0 [uncovered]
// REPORT-DAG: bin two_high: 1 [covered]
// REPORT-DAG: bin two_default: 2 [excluded] {default}
// REPORT-DAG: coverpoint small_four: 3/5
// REPORT-DAG: bin four_exact: 2 [covered]
// REPORT-DAG: bin four_range: 3 [covered]
// REPORT-DAG: bin four_unknown_neighbors: 0 [uncovered]
// REPORT-DAG: bin four_high: 1 [covered]
// REPORT-DAG: bin four_zero: 0 [uncovered]
// REPORT-DAG: bin four_default: 3 [excluded] {default}
