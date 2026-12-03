// cxxtest: C++ with the modern toolchain on the DSi (docs/TOOLCHAIN.md): static constructors, exceptions (EHABI unwinding),
// the standard containers and strings, iostreams, virtual calls. Prints one line per check; the exit status is the failures.
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include <algorithm>

static int passed, failed;
static void result(const char *name, bool ok, const std::string &detail)
{
	std::cout << name << std::string(name[0] ? 12 - std::string(name).size() : 0, ' ') << ' ' << (ok ? "PASS" : "FAIL") << "  "
		  << detail << std::endl;
	(ok ? passed : failed)++;
}

struct Global {
	int v;
	Global() : v(1234) {}
};
static Global global;

struct Shape {
	virtual ~Shape() {}
	virtual double area() const = 0;
};
struct Square : Shape {
	double s;
	explicit Square(double s) : s(s) {}
	double area() const override { return s * s; }
};

static int thrower(int n)
{
	if (n > 3) throw std::runtime_error("deep " + std::to_string(n));
	return thrower(n + 1) + 1;
}

int main()
{
	std::cout << "cxxtest: C++" << __cplusplus / 100 % 100 << " with GCC " << __GNUC__ << "." << __GNUC_MINOR__ << std::endl;
	result("global-ctor", global.v == 1234, "static object constructed before main");
	std::string caught;
	try {
		thrower(0);
	} catch (const std::exception &e) {
		caught = e.what();
	}
	result("exceptions", caught == "deep 4", "caught \"" + caught + "\" through 5 frames");
	std::vector<int> v;
	for (int i = 0; i < 1000; i++) v.push_back((i * 7919) % 1000);
	std::sort(v.begin(), v.end());
	result("vector", v.size() == 1000 && v[0] == 0 && v[999] == 999, "1000 ints sorted");
	std::map<std::string, int> m;
	for (const char *w : {"dsi", "linux", "gcc", "dsi"}) m[w]++;
	result("map", m.size() == 3 && m["dsi"] == 2, "word counts");
	std::unique_ptr<Shape> sh(new Square(3));
	result("virtual", sh->area() == 9.0, "Square(3).area() = 9");
	std::ostringstream os;
	os << 3.5 << ' ' << 1234567890123LL << ' ' << std::hex << 255;
	result("iostream", os.str() == "3.5 1234567890123 ff", "\"" + os.str() + "\"");
	std::cout << "cxxtest: " << passed << " passed, " << failed << " failed" << std::endl;
	return failed;
}
