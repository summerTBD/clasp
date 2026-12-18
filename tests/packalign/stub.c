#pragma pack(push,1)
struct P { unsigned char a; int b; unsigned char c; };
#pragma pack(pop)

int sum_p(struct P p) { return (int)p.a + p.b + (int)p.c; }
struct P make_p(unsigned char a, int b, unsigned char c) {
  struct P p;
  p.a = a; p.b = b; p.c = c;
  return p;
}

#pragma pack(push,4)
struct Q { unsigned char a; long long b; unsigned char c; };
#pragma pack(pop)

long long sum_q(struct Q q) { return (long long)q.a + q.b + (long long)q.c; }
