typedef enum logic signed [7:0] { COUNT = 2 } delay_kind;
typedef delay_kind delay_alias;
delay_alias aliased_delay;

enum bit [3:0] { ANON_COUNT = 3 } anonymous_delay;

sequence named_bound(int n, bit a, bit b);
  a ##(n + COUNT) b;
endsequence

sequence anonymous_bound(int n, bit a, bit b);
  a ##(n + ANON_COUNT) b;
endsequence
