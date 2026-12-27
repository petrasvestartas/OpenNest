#include "GeneticAlgorithm.h"
#include <limits>
#include <cmath>

namespace nest {

GeneticAlgorithm::GeneticAlgorithm(
    const std::vector<std::shared_ptr<NFP>>& adam, const NestConfig& config
)
    : Config(config) {
    if (config.seed > -1)
        r = Random(config.seed);
    else
        r = Random();

    // The first individual has the given order. Angles are steps of 360 / rotations: with any other
    // angle the cache of no-fit polygons would hardly ever hit.
    std::vector<float> angles(adam.size());

    for (size_t i = 0; i < adam.size(); i++) {
        // Per-part rotation override (rotationCount > 0): draw from the part's own set.
        angles[i] = drawAngle(*adam[i]);
    }

    PopulationItem first;
    first.placements = adam;
    first.Rotation = angles;
    first.rotationLocked.assign(adam.size(), 0);

    // Replay (NestConfig::seedRotations, inputOrder only): the first individual uses the given
    // angles as locked genes, so a layout found elsewhere is rebuilt part by part.
    if (config.inputOrder && config.seedRotations.size() == adam.size()) {
        for (size_t i = 0; i < adam.size(); i++) {
            if (!std::isfinite(config.seedRotations[i]))
                continue;

            first.Rotation[i] = config.seedRotations[i];
            first.rotationLocked[i] = 1;
        }
    }

    population.push_back(first);

    // Canonical: fill the rest of the population by mutating the seed.
    const bool policies = config.policyGene && !config.faithful;
    const bool perPart = policies && config.policyGene == 2;

    if (policies && !perPart)
        population[0].policy = 0;

    if (perPart)
        population[0].partPolicy.assign(adam.size(), 0);

    seen.insert(keyOf(population[0]));

    while (static_cast<int>(population.size()) < config.populationSize) {
        PopulationItem child = this->mutate(population[0]);

        // every criterion is represented from the start; the seed order is tried with each one
        if (policies) {
            const int pol = static_cast<int>(population.size()) % NestConfig::policyCount;
            const bool uniform = static_cast<int>(population.size()) < NestConfig::policyCount;

            if (uniform) {
                child.placements = population[0].placements;
                child.Rotation = population[0].Rotation;
                child.rotationLocked = population[0].rotationLocked;
            }

            if (perPart) {
                child.partPolicy.assign(child.placements.size(), static_cast<signed char>(pol));

                if (!uniform)
                    for (signed char& pp : child.partPolicy)
                        if (r.NextDouble() < 0.3)
                            pp = static_cast<signed char>(std::min(
                                NestConfig::policyCount - 1,
                                static_cast<int>(r.NextDouble() * NestConfig::policyCount)
                            ));
            } else {
                child.policy = pol;
            }

            seen.insert(keyOf(child));
        } else {
            finishChild(child);
        }

        population.push_back(child);
    }
}

bool GeneticAlgorithm::geneMatters(const NFP& part) const {
    // exactFit: the first part of a sheet and the plain individuals follow it
    if (!Config.tryAllRotations || Config.exactFit)
        return true;

    if (Config.smartRotations && part.rotationCount == 0 && !part.ownAngles.empty())
        return true;

    int n;

    if (part.rotationCount > 0)
        n = part.rotationCount;
    else
        n = Config.rotations;

    return n > 8; // <= 8: placement tries every orientation of the grid
}

uint64_t GeneticAlgorithm::keyOf(const PopulationItem& p) const {
    uint64_t k = 1469598103934665603ULL;
    auto mix = [&k](uint64_t v) {
        k ^= v + 0x9e3779b97f4a7c15ULL + (k << 6) + (k >> 2);
        k *= 1099511628211ULL;
    };

    for (size_t i = 0; i < p.placements.size(); i++) {
        const NFP& part = *p.placements[i];
        mix(static_cast<uint64_t>(part.source.value_or(part.Id)) + 1);

        if (geneMatters(part))
            mix(static_cast<uint64_t>(std::llround(p.Rotation[i] * 1024.0)) + 7919);
    }

    mix(static_cast<uint64_t>(p.policy + 2));

    for (signed char pp : p.partPolicy)
        mix(static_cast<uint64_t>(pp + 3));

    return k;
}

// Order-altering: one part leaves its place and re-enters at a random one (its gene travels along).
void GeneticAlgorithm::insertMove(PopulationItem& p) {
    const size_t n = p.placements.size();

    if (n < 2)
        return;

    size_t from = static_cast<size_t>(r.NextDouble() * n);
    size_t to = static_cast<size_t>(r.NextDouble() * n);

    if (from >= n)
        from = n - 1;

    if (to >= n)
        to = n - 1;

    if (from == to)
        return;

    std::shared_ptr<nest::NFP> part = p.placements[from];
    float rot = p.Rotation[from];
    p.placements.erase(p.placements.begin() + from);
    p.Rotation.erase(p.Rotation.begin() + from);
    p.placements.insert(p.placements.begin() + to, part);
    p.Rotation.insert(p.Rotation.begin() + to, rot);

    if (p.partPolicy.size() == n) {
        signed char pol = p.partPolicy[from];
        p.partPolicy.erase(p.partPolicy.begin() + from);
        p.partPolicy.insert(p.partPolicy.begin() + to, pol);
    }

    if (p.rotationLocked.size() == n) {
        char lock = p.rotationLocked[from];
        p.rotationLocked.erase(p.rotationLocked.begin() + from);
        p.rotationLocked.insert(p.rotationLocked.begin() + to, lock);
    }
}

// Order-altering: exchange two parts of different sources (genes travel along).
void GeneticAlgorithm::randomSwap(PopulationItem& p) {
    const size_t n = p.placements.size();

    if (n < 2)
        return;

    for (int attempt = 0; attempt < 8; attempt++) {
        size_t a = static_cast<size_t>(r.NextDouble() * n);
        size_t b = static_cast<size_t>(r.NextDouble() * n);

        if (a >= n)
            a = n - 1;

        if (b >= n)
            b = n - 1;

        if (a == b)
            continue;

        if (p.placements[a]->source.value_or(-1 - p.placements[a]->Id) ==
            p.placements[b]->source.value_or(-1 - p.placements[b]->Id))
            continue;

        std::swap(p.placements[a], p.placements[b]);
        std::swap(p.Rotation[a], p.Rotation[b]);

        if (p.rotationLocked.size() == n)
            std::swap(p.rotationLocked[a], p.rotationLocked[b]);

        if (p.partPolicy.size() == n)
            std::swap(p.partPolicy[a], p.partPolicy[b]);

        return;
    }
}

void GeneticAlgorithm::finishChild(PopulationItem& child) {
    if (Config.faithful)
        return;

    struct Count {
        GeneticAlgorithm& g;
        PopulationItem& c;

        ~Count() {
            g.statCreated++;

            if (g.statKeys.insert(g.keyOf(c)).second)
                g.statNew++;
        }
    } count{*this, child};

    if (Config.policyGene == 1 && r.NextDouble() < 0.15)
        child.policy = std::min(
            NestConfig::policyCount - 1, static_cast<int>(r.NextDouble() * NestConfig::policyCount)
        );

    if (Config.policyGene == 2 && !child.partPolicy.empty()) {
        const double rate = std::max(0.01 * Config.mutationRate, 1.0 / child.partPolicy.size());

        for (signed char& pp : child.partPolicy)
            if (r.NextDouble() < rate)
                pp = static_cast<signed char>(std::min(
                    NestConfig::policyCount - 1,
                    static_cast<int>(r.NextDouble() * NestConfig::policyCount)
                ));
    }

    if (!Config.inputOrder && Config.insertMutationRate > 0 &&
        r.NextDouble() < Config.insertMutationRate)
        insertMove(child);

    if (!Config.dedupIndividuals)
        return;

    if (!Config.inputOrder) {
        for (int attempt = 0; attempt < 12 && seen.count(keyOf(child)); attempt++)
            randomSwap(child);
    }

    seen.insert(keyOf(child));
}

float GeneticAlgorithm::drawAngle(const NFP& part) {
    if (Config.smartRotations && part.rotationCount == 0 && !part.ownAngles.empty()) {
        // The part's own angles half of the time; placement compares all candidates anyway. Without
        // smartRotations no extra random number is drawn, which would change every layout.
        if (r.NextDouble() < 0.5) {
            size_t k = static_cast<size_t>(std::floor(r.NextDouble() * part.ownAngles.size()));

            if (k >= part.ownAngles.size())
                k = part.ownAngles.size() - 1;

            if (Config.inputOrder)
                return canonicalAngle(part.ownAngles[k], 0);

            return part.ownAngles[k];
        }
    }

    int effRot;

    if (part.rotationCount > 0)
        effRot = part.rotationCount;
    else
        effRot = Config.rotations;

    float angle = static_cast<float>(std::floor(r.NextDouble() * effRot)) * (360.0f / effRot);

    if (Config.inputOrder)
        return canonicalAngle(angle, part.rotationCount);

    return angle;
}

// Canonical C# mutate: per gene, prob 0.01*mutationRate to swap with the NEXT part, and
// independently the same prob to re-roll its angle. Matches the original engine's RNG call order
// exactly.
PopulationItem GeneticAlgorithm::mutate(const PopulationItem& p) {
    PopulationItem clone;
    clone.placements = p.placements;
    clone.Rotation = p.Rotation;
    clone.policy = p.policy;
    clone.partPolicy = p.partPolicy;
    clone.rotationLocked = p.rotationLocked;

    double rate = 0.01 * Config.mutationRate;

    for (size_t i = 0; i < clone.placements.size(); i++) {
        if (r.NextDouble() < rate) {
            size_t j = i + 1;

            if (!Config.inputOrder && j < clone.placements.size())
                std::swap(clone.placements[i], clone.placements[j]);
        }

        if (r.NextDouble() < rate) {
            // Per-part rotation override: draw from THIS part's own orientation set
            // (rotationCount > 0), else the global setting. Same RNG call order either
            // way, so determinism holds when no overrides are present.
            clone.Rotation[i] = drawAngle(*clone.placements[i]);

            // Fixed order: impose the new angle, or hand the choice back to the placement.
            if (Config.inputOrder)
                clone.rotationLocked[i] = !clone.rotationLocked[i] || r.NextDouble() < 0.5;
        }
    }

    return clone;
}

std::vector<PopulationItem> GeneticAlgorithm::mate(
    const PopulationItem& male, const PopulationItem& female
) {
    int cutpoint = static_cast<int>(std::round(
        std::min(std::max(r.NextDouble(), 0.1), 0.9) *
        (static_cast<int>(male.placements.size()) - 1)
    ));

    std::vector<std::shared_ptr<NFP>> gene1(
        male.placements.begin(), male.placements.begin() + cutpoint
    );
    std::vector<float> rot1(male.Rotation.begin(), male.Rotation.begin() + cutpoint);
    std::vector<char> lock1(male.rotationLocked.begin(), male.rotationLocked.begin() + cutpoint);

    std::vector<std::shared_ptr<NFP>> gene2(
        female.placements.begin(), female.placements.begin() + cutpoint
    );
    std::vector<float> rot2(female.Rotation.begin(), female.Rotation.begin() + cutpoint);
    std::vector<char> lock2(
        female.rotationLocked.begin(), female.rotationLocked.begin() + cutpoint
    );

    // Fill gene1 with missing from female
    for (size_t i = 0; i < female.placements.size(); i++) {
        bool found = false;

        for (std::shared_ptr<NFP>& g : gene1) {
            if (g->Id == female.placements[i]->Id) {
                found = true;
                break;
            }
        }

        if (!found) {
            gene1.push_back(female.placements[i]);
            rot1.push_back(female.Rotation[i]);
            lock1.push_back(female.rotationLocked[i]);
        }
    }

    // Fill gene2 with missing from male
    for (size_t i = 0; i < male.placements.size(); i++) {
        bool found = false;

        for (std::shared_ptr<NFP>& g : gene2) {
            if (g->Id == male.placements[i]->Id) {
                found = true;
                break;
            }
        }

        if (!found) {
            gene2.push_back(male.placements[i]);
            rot2.push_back(male.Rotation[i]);
            lock2.push_back(male.rotationLocked[i]);
        }
    }

    PopulationItem child1;
    child1.placements = gene1;
    child1.Rotation = rot1;
    child1.policy = male.policy;
    child1.rotationLocked = lock1;

    PopulationItem child2;
    child2.placements = gene2;
    child2.Rotation = rot2;
    child2.policy = female.policy;
    child2.rotationLocked = lock2;

    // per-part placement rules follow their part
    auto carry = [](PopulationItem& child, const PopulationItem& a, const PopulationItem& b) {
        if (a.partPolicy.size() != a.placements.size() ||
            b.partPolicy.size() != b.placements.size())
            return;

        child.partPolicy.reserve(child.placements.size());

        for (size_t k = 0; k < child.placements.size(); k++) {
            const PopulationItem& from =
                (k < a.placements.size() && a.placements[k] == child.placements[k]) ? a : b;
            signed char pol = 0;

            for (size_t q = 0; q < from.placements.size(); q++)
                if (from.placements[q] == child.placements[k]) {
                    pol = from.partPolicy[q];
                    break;
                }

            child.partPolicy.push_back(pol);
        }
    };
    carry(child1, male, female);
    carry(child2, female, male);

    return {child1, child2};
}

// Canonical C# generation(): sort, keep single elite, fill with mutated offspring of weighted
// parents. Selection is index-based so excluding the male shrinks the weight denominator exactly
// like C# (PopulationItem is a reference type there); RNG call order is one NextDouble per
// selection.
void GeneticAlgorithm::generation() {
    std::sort(
        population.begin(), population.end(), [](const PopulationItem& a, const PopulationItem& b) {
            double fa;

            if (a.fitness.has_value())
                fa = a.fitness.value();
            else
                fa = std::numeric_limits<double>::max();

            double fb;

            if (b.fitness.has_value())
                fb = b.fitness.value();
            else
                fb = std::numeric_limits<double>::max();

            return fa < fb;
        }
    );

    auto pickIndex = [&](int excludeIdx) -> int {
        std::vector<int> idx;
        idx.reserve(population.size());

        for (int i = 0; i < static_cast<int>(population.size()); i++)
            if (i != excludeIdx)
                idx.push_back(i);

        if (idx.empty())
            return 0;

        double rand = r.NextDouble();
        float lower = 0;
        float weight = 1.0f / static_cast<float>(idx.size());
        float upper = weight;

        for (int i = 0; i < static_cast<int>(idx.size()); i++) {
            if (rand >= lower && rand < upper)
                return idx[i];

            lower = upper;
            upper += 2.0f * weight *
                     ((static_cast<float>(idx.size()) - i) / static_cast<float>(idx.size()));
        }

        return idx[0];
    };

    std::vector<PopulationItem> newpop;
    newpop.push_back(population[0]); // single elite (retains its fitness)

    while (static_cast<int>(newpop.size()) < Config.populationSize) {
        int maleIdx = pickIndex(-1);
        int femaleIdx = pickIndex(maleIdx);
        std::vector<PopulationItem> children = mate(population[maleIdx], population[femaleIdx]);
        PopulationItem c0 = this->mutate(children[0]);
        finishChild(c0);
        newpop.push_back(c0);

        if (static_cast<int>(newpop.size()) < Config.populationSize) {
            PopulationItem c1 = this->mutate(children[1]);
            finishChild(c1);
            newpop.push_back(c1);
        }
    }

    population = newpop;
}

} // namespace nest
