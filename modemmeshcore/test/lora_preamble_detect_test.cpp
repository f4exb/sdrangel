// LoRaPreambleDetector unit test: threshold, noise rejection, weak-window
// tolerance/mask, ring ordering, and SF12 + sampling clock offset detection.

#include "util/lora_preamble_detect.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

static int fails = 0;

#define REQUIRE(c, m) do { if (!(c)) { std::fprintf(stderr, "FAIL: %s\n", m); fails++; } } while (0)

namespace
{

void feed(LoRaPreambleDetector& d, const std::vector<std::vector<float>>& wins)
{
    for (const auto& w : wins) {
        const unsigned int i = d.prepareStore();
        float* s = d.slot(i);
        std::copy(w.begin(), w.end(), s);
        d.commitStore();
    }
}

std::vector<float> spec(int nb, int strongBin, float strongVal)
{
    std::vector<float> v(nb, 1.0f);
    if (strongBin >= 0) {
        v[strongBin] = strongVal;
    }
    return v;
}

// Squared magnitude of the rectangular-windowed matched filter response of a
// chirp whose dechirped peak sits at fractional bin offset u from a bin.
float kernel(int nb, double u)
{
    const double s = std::sin(M_PI * u);
    const double q = std::sin(M_PI * u / nb);
    if (std::fabs(q) < 1e-12) {
        return 1.0f;
    }
    return static_cast<float>((s / (nb * q)) * (s / (nb * q)));
}

// Simulate n dechirped windows with a sampling clock offset ppm: window w's
// peak drifts by ppm * 1e-6 * nb * w bins. Returns true when detected.
bool simulate(int sf, int n, double ppm, double peakRatio, unsigned seed)
{
    const int nb = 1 << sf;
    std::mt19937 rng(seed);
    std::exponential_distribution<float> noise(1.0f);
    const double driftPerSym = ppm * 1e-6 * nb;
    const int k0 = nb / 4;

    LoRaPreambleDetector d;
    d.init(n, nb);

    for (int w = 0; w < n; ++w) {
        const unsigned int slot = d.prepareStore();
        float* v = d.slot(slot);
        for (int k = 0; k < nb; ++k) {
            v[k] = noise(rng);
        }
        const double centre = k0 + driftPerSym * w;
        for (int k = 0; k < nb; ++k) {
            const double u = std::fmod(centre - k + nb * 1.5, static_cast<double>(nb)) - nb / 2.0;
            v[k] += peakRatio * kernel(nb, u);
        }
        d.commitStore();
        unsigned int khat = 0;
        if (d.isFull() && d.evaluate(khat)) {
            return true;
        }
    }
    return false;
}

} // namespace

int main()
{
    std::printf("LoRaPreambleDetector test\n");
    const int nb = 64;

    {
        LoRaPreambleDetector d;
        d.init(8, nb);
        REQUIRE(d.threshold() > 0.0f, "threshold computed");
        std::vector<std::vector<float>> wins;
        for (int i = 0; i < 8; ++i) {
            wins.push_back(spec(nb, 10, 100.0f));
        }
        feed(d, wins);
        unsigned int khat = 0;
        REQUIRE(d.isFull(), "isFull after 8 windows");
        REQUIRE(d.evaluate(khat) && khat == 10, "clean preamble detected at bin 10");
    }
    {
        LoRaPreambleDetector d;
        d.init(8, nb);
        std::vector<std::vector<float>> wins;
        for (int i = 0; i < 8; ++i) {
            wins.push_back(spec(nb, -1, 1.0f));
        }
        feed(d, wins);
        unsigned int khat = 0;
        REQUIRE(!d.evaluate(khat), "noise-only rejected");
    }
    {
        LoRaPreambleDetector d;
        d.init(8, nb);
        std::vector<std::vector<float>> wins;
        for (int i = 0; i < 8; ++i) {
            wins.push_back(spec(nb, 10, 100.0f));
        }
        wins[3] = spec(nb, 3, 100.0f);
        feed(d, wins);
        unsigned int khat = 0;
        REQUIRE(d.evaluate(khat) && khat == 10, "one wrong-dominant-bin window tolerated");
        REQUIRE(d.isStrong(0) && d.isStrong(2) && !d.isStrong(3) && d.isStrong(7),
                "weak window 3 flagged, strong windows flagged");
    }
    {
        LoRaPreambleDetector d;
        d.init(8, nb);
        std::vector<std::vector<float>> wins;
        wins.push_back(spec(nb, 10, 500.0f));
        for (int i = 1; i < 8; ++i) {
            wins.push_back(spec(nb, -1, 1.0f));
        }
        feed(d, wins);
        unsigned int khat = 0;
        REQUIRE(!d.evaluate(khat), "single strong window rejected");
    }
    {
        LoRaPreambleDetector d;
        d.init(8, nb);
        std::vector<std::vector<float>> wins;
        wins.push_back(spec(nb, -1, 1.0f));
        for (int i = 1; i < 8; ++i) {
            wins.push_back(spec(nb, 10, 100.0f));
        }
        feed(d, wins);
        unsigned int khat = 0;
        REQUIRE(!d.evaluate(khat), "oldest window without preamble rejected");
    }
    {
        LoRaPreambleDetector d;
        d.init(8, nb);
        std::vector<std::vector<float>> wins;
        for (int i = 0; i < 8; ++i) {
            wins.push_back(spec(nb, 10, 100.0f));
        }
        wins[2] = spec(nb, 3, 100.0f);
        wins[4] = spec(nb, 3, 100.0f);
        wins[6] = spec(nb, 3, 100.0f);
        feed(d, wins);
        unsigned int khat = 0;
        REQUIRE(!d.evaluate(khat), "three weak windows out of eight rejected");
    }
    {
        LoRaPreambleDetector d;
        d.init(4, nb);
        std::vector<std::vector<float>> wins;
        for (int i = 0; i < 4; ++i) {
            wins.push_back(spec(nb, i, 10.0f + i));
        }
        feed(d, wins);
        REQUIRE(d.slotAt(0) == 0 && d.slotAt(3) == 3, "chronological slots after first fill");
        REQUIRE(d.prepareStore() == 0, "prepareStore overwrites the oldest slot");
        float* s = d.slot(d.prepareStore());
        for (int k = 0; k < nb; ++k) {
            s[k] = 1.0f;
        }
        d.commitStore();
        REQUIRE(d.slotAt(0) == 1 && d.slotAt(3) == 0, "ring order after overwrite");
        unsigned int khat = 0;
        REQUIRE(!d.evaluate(khat), "oldest window dropped after overwrite");

        for (int i = 0; i < 4; ++i) {
            const unsigned int sl = d.prepareStore();
            float* sp = d.slot(sl);
            for (int k = 0; k < nb; ++k) {
                sp[k] = (k == 7) ? 100.0f : 1.0f;
            }
            d.commitStore();
        }
        REQUIRE(d.evaluate(khat) && khat == 7, "ring wraps and still detects bin 7");
    }

    // Saved quarter-symbol lookup: after wrapping the ring, the samples before
    // the newest window come from the tail of the previous chronological window
    // (nSaved > 0 with negative netStart), not from the newest window start.
    {
        const unsigned int n = 4U;
        const unsigned int nb = 4U;
        const size_t span = 8U;
        const size_t bufferSize = (n + 3U) * span;
        LoRaPreambleDetector d;
        d.init(n, nb);
        std::vector<int> ring(bufferSize, -1);

        // Store n + 1 windows: ring slots hold w1..w4 and head wraps to slot 1.
        for (unsigned int w = 0; w < n + 1U; ++w) {
            const unsigned int slot = d.prepareStore();
            for (size_t j = 0; j < span; ++j) {
                ring[slot * span + j] = static_cast<int>(w * 100U + j);
            }
            d.commitStore();
        }

        const unsigned int oldestSlot = d.slotAt(0);
        REQUIRE(oldestSlot == 1U, "wrapped ring starts at slot 1");
        rotateLoRaPreambleRing(ring, n, oldestSlot, span);
        REQUIRE(ring[0] == 100 && ring[span] == 200
                && ring[2U * span] == 300 && ring[3U * span] == 400,
                "ring rotated chronologically");
        REQUIRE(ring[n * span] == -1, "extra saved storage not rotated");

        // netStart = -2: the two saved samples come from the previous window
        // tail (chronological window w3), not from the newest window start.
        const int netStart = -2;
        const size_t idx0 = savedLoRaPreambleSampleIndex(n, ring.size(), span, netStart, 0);
        const size_t idx1 = savedLoRaPreambleSampleIndex(n, ring.size(), span, netStart, 1);
        REQUIRE(idx0 == 2U * span + span - 2U && ring[idx0] == 306,
                "saved sample 0 reads previous window tail");
        REQUIRE(idx1 == 2U * span + span - 1U && ring[idx1] == 307,
                "saved sample 1 reads previous window tail");
    }

    // Non-wrapped ring: chronological order already starts at slot 0.
    {
        const unsigned int n = 4U;
        const unsigned int nb = 4U;
        const size_t span = 8U;
        LoRaPreambleDetector d;
        d.init(n, nb);
        std::vector<int> ring((n + 3U) * span, -1);

        for (unsigned int w = 0; w < n; ++w) {
            const unsigned int slot = d.prepareStore();
            for (size_t j = 0; j < span; ++j) {
                ring[slot * span + j] = static_cast<int>(w * 100U + j);
            }
            d.commitStore();
        }

        const unsigned int oldestSlot = d.slotAt(0);
        REQUIRE(oldestSlot == 0U, "unwrapped ring starts at slot 0");
        rotateLoRaPreambleRing(ring, n, oldestSlot, span);
        REQUIRE(ring[3U * span] == 300, "unwrapped ring keeps its order");
        const size_t idx = savedLoRaPreambleSampleIndex(n, ring.size(), span, -2, 0);
        REQUIRE(idx == 2U * span + span - 2U && ring[idx] == 206,
                "unwrapped saved sample reads previous window tail");
    }

    // SF12, MeshCore long preamble (n = 29), sampling clock offset up to 20 ppm.
    for (double ppm : {0.0, 10.0, 20.0, -20.0}) {
        int detected = 0;
        for (int t = 0; t < 20; ++t) {
            if (simulate(12, 29, ppm, 10.0, 1000U + t)) {
                detected++;
            }
        }
        char msg[128];
        std::snprintf(msg, sizeof(msg), "SF12 n=29 ppm=%+.0f detected %d/20", ppm, detected);
        REQUIRE(detected == 20, msg);
    }

    if (fails) {
        std::printf("FAILED %d\n", fails);
    } else {
        std::printf("ALL OK\n");
    }
    return fails ? 1 : 0;
}
