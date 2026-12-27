// Part of NfpWorker.cpp (included there, inside namespace nest): one candidate from the genetic
// search through pair precompute and placement.

// =============================================================================
// Worker coordination
// =============================================================================

void NfpWorker::sync() {
    auto start = std::chrono::high_resolution_clock::now();

    auto placement = placeParts(
        data.sheets,
        std::vector<std::shared_ptr<NFP>>(parts_vec.begin(), parts_vec.end()),
        data.config,
        index
    );

    auto end = std::chrono::high_resolution_clock::now();
    LastPlacePartTime = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    placement.index = data.index;

    if (ResponseAction) {
        ResponseAction(placement);
    }
}

void NfpWorker::BackgroundStart(DataInfo d) {
    this->data = d;
    index = d.index;
    auto& individual = d.individual;
    auto& parts = individual.placements;
    auto& rotations = individual.Rotation;
    auto& ids = d.ids;
    auto& sources = d.sources;
    auto& children = d.children;

    for (size_t i = 0; i < parts.size(); i++) {
        parts[i]->Rotation = rotations[i];
        parts[i]->rotationLocked = individual.rotationLocked[i] != 0;

        if (i < individual.partPolicy.size())
            parts[i]->placePolicy = individual.partPolicy[i];
        else
            parts[i]->placePolicy = -1;

        parts[i]->Id = ids[i];
        parts[i]->source = sources[i];

        if (!d.config.simplify) {
            parts[i]->children = children[i];
        }
    }

    for (size_t i = 0; i < d.sheets.size(); i++) {
        d.sheets[i]->Id = d.sheetids[i];
        d.sheets[i]->source = d.sheetsources[i];
        d.sheets[i]->children = d.sheetchildren[i];
    }

    // preprocess — O(1) dedup via key set (inpairs was a linear scan inside the pair loop)
    std::vector<NfpPair> pairs;
    std::unordered_set<uint64_t> pairKeys;

    for (size_t i = 0; i < parts.size(); i++) {
        auto& B = parts[i];

        for (size_t j = 0; j < i; j++) {
            auto& A = parts[j];
            NfpPair key;
            key.A = A.get();
            key.B = B.get();
            key.ARotation = A->Rotation;
            key.BRotation = B->Rotation;
            key.Asource = A->source.value();
            key.Bsource = B->source.value();

            DbCacheKey doc;
            doc.A = A->source.value();
            doc.B = B->source.value();
            doc.ARotation = A->Rotation;
            doc.BRotation = B->Rotation;

            // Symmetric cache: these pairs are served (and computed on demand) from base entries.
            if (SymmetricNfp && latticeAngle(key.ARotation) && latticeAngle(key.BRotation))
                continue;

            uint64_t pk = makeProcessKey(
                key.Asource,
                key.Bsource,
                key.ARotation,
                key.BRotation
            );

            if (pairKeys.insert(pk).second && !window->db->has(doc)) {
                pairs.push_back(key);
            }
        }
    }

    this->parts_vec = std::vector<std::shared_ptr<NFP>>(parts.begin(), parts.end());

    if (!pairs.empty()) {
        auto ret1 = pmapDeepNest(pairs);
        thenDeepNest(ret1, parts);
    } else {
        sync();
    }
}

SheetPlacement NfpWorker::evaluateCandidate(DataInfo d) {
    // Same logic as BackgroundStart + sync, but on LOCAL transient state so it is safe to run
    // concurrently for many candidates on one worker (the caches it touches are mutex-protected).
    auto& individual = d.individual;
    auto& parts = individual.placements; // deep-cloned by caller -> safe to mutate
    auto& rotations = individual.Rotation;
    auto& ids = d.ids;
    auto& sources = d.sources;
    auto& children = d.children;

    for (size_t i = 0; i < parts.size(); i++) {
        parts[i]->Rotation = rotations[i];
        parts[i]->rotationLocked = individual.rotationLocked[i] != 0;

        if (i < individual.partPolicy.size())
            parts[i]->placePolicy = individual.partPolicy[i];
        else
            parts[i]->placePolicy = -1;

        parts[i]->Id = ids[i];
        parts[i]->source = sources[i];

        if (!d.config.simplify) {
            parts[i]->children = children[i]; // caller supplies isolated (cloned) children
        }
    }
    // NOTE: d.sheets already have Id/source/children assigned by the caller (read-only here).

    // Build the set of part-pair NFPs this candidate needs that aren't already cached.
    // O(1) dedup via key set (inpairs was a linear scan inside the pair loop).
    std::vector<NfpPair> pairs;
    std::unordered_set<uint64_t> pairKeys;

    for (size_t i = 0; i < parts.size(); i++) {
        auto& B = parts[i];

        for (size_t j = 0; j < i; j++) {
            auto& A = parts[j];
            NfpPair key;
            key.A = A.get();
            key.B = B.get();
            key.ARotation = A->Rotation;
            key.BRotation = B->Rotation;
            key.Asource = A->source.value();
            key.Bsource = B->source.value();

            DbCacheKey doc;
            doc.A = A->source.value();
            doc.B = B->source.value();
            doc.ARotation = A->Rotation;
            doc.BRotation = B->Rotation;

            // Symmetric cache: these pairs are served (and computed on demand) from base entries.
            if (SymmetricNfp && latticeAngle(key.ARotation) && latticeAngle(key.BRotation))
                continue;

            uint64_t pk = makeProcessKey(
                key.Asource,
                key.Bsource,
                key.ARotation,
                key.BRotation
            );

            if (pairKeys.insert(pk).second && !window->db->has(doc)) {
                pairs.push_back(key);
            }
        }
    }

    std::vector<std::shared_ptr<NFP>> localParts(parts.begin(), parts.end());

    if (LayoutEnd > 0) { // as in prewarmSymmetric
        long long needed = Work;

        for (const NfpPair& pair : pairs)
            needed += pairWork(pair.A->length(), pair.B->length());

        if (needed > LayoutEnd)
            pairs.clear();
    }

    if (!pairs.empty()) {
        auto ret1 = pmapDeepNest(pairs);

        // thenDeepNest, but WITHOUT the trailing sync() (we return the placement instead).
        for (size_t i = 0; i < ret1.size(); i++) {
            if (aborted())
                break;

            thenIterate(ret1[i], localParts);
        }
    }

    auto placement = placeParts(
        d.sheets,
        localParts,
        d.config,
        d.index
    );
    placement.index = d.index;

    return placement;
}

std::shared_ptr<NFP> NfpWorker::getPart(
    int source, const std::vector<std::shared_ptr<NFP>>& parts
) {
    for (size_t k = 0; k < parts.size(); k++) {
        if (parts[k]->source.has_value() && parts[k]->source.value() == source) {
            return parts[k];
        }
    }

    return nullptr;
}

void NfpWorker::thenIterate(NfpPair& processed, const std::vector<std::shared_ptr<NFP>>& parts) {
    // Entry skipped by an abort/deadline in pmapDeepNest (sources flagged -1): never cache it — an
    // empty doc under a real key would wrongly mark that pair "no NFP" for the rest of the solve.
    if (processed.Asource < 0 || processed.Bsource < 0)
        return;

    auto A = getPart(processed.Asource, parts);
    auto B = getPart(processed.Bsource, parts);

    std::vector<std::shared_ptr<NFP>> Achildren;

    if (A && !A->children.empty()) {
        for (size_t j = 0; j < A->children.size(); j++) {
            Achildren.push_back(
                std::make_shared<NFP>(rotatePolygon(*A->children[j], processed.ARotation))
            );
        }
    }

    if (!Achildren.empty()) {
        auto Brotated = std::make_shared<NFP>(rotatePolygon(*B, processed.BRotation));
        auto bbounds = GeometryUtil::getPolygonBounds(*Brotated);
        std::vector<std::shared_ptr<NFP>> cnfp;

        for (size_t j = 0; j < Achildren.size(); j++) {
            auto cbounds = GeometryUtil::getPolygonBounds(*Achildren[j]);

            if (cbounds.width > bbounds.width && cbounds.height > bbounds.height) {
                auto innerResult = getInnerNfp(
                    *Achildren[j],
                    *Brotated,
                    1,
                    data.config
                );

                if (!innerResult.empty()) {
                    cnfp.insert(cnfp.end(), innerResult.begin(), innerResult.end());
                }
            }
        }

        if (processed.nfp) {
            // Replace pocket/hole children with the precise hole inner-NFPs, but KEEP
            // forbidden lobes — they are real exclusion regions of a multi-region NFP.
            processed.nfp->children.erase(
                std::remove_if(
                    processed.nfp->children.begin(), processed.nfp->children.end(),
                    [](const std::shared_ptr<NFP>& c) {
                        return !c->forbiddenLobe;
                    }
                ),
                processed.nfp->children.end()
            );

            for (auto& c : cnfp) {
                processed.nfp->children.push_back(c);
            }
        }
    }

    DbCacheKey doc;
    doc.A = processed.Asource;
    doc.B = processed.Bsource;
    doc.ARotation = processed.ARotation;
    doc.BRotation = processed.BRotation;

    if (processed.nfp) {
        doc.nfp = {processed.nfp};
    }

    if (window->db->insert(doc) && A && B)
        Work += pairWork(A->length(), B->length());
}

void NfpWorker::thenDeepNest(
    std::vector<NfpPair>& processed, const std::vector<std::shared_ptr<NFP>>& parts
) {
    if (UseParallel && processed.size() > 1) {
        int n = static_cast<int>(processed.size());
        int numThreads = std::min(maxThreads(), n);

        if (numThreads < 1)
            numThreads = 1;

        auto worker = [&](int threadId) {
            for (int i = threadId; i < n; i += numThreads) {
                if (aborted())
                    return; // cooperative budget/cancel (hole inner-NFPs are heavy)

                thenIterate(processed[i], parts);
            }
        };

        std::vector<std::thread> threads;

        for (int t = 1; t < numThreads; t++) {
            threads.emplace_back(worker, t);
        }

        worker(0);

        for (auto& t : threads)
            t.join();
    } else {
        for (size_t i = 0; i < processed.size(); i++) {
            if (aborted())
                break;

            thenIterate(processed[i], parts);
        }
    }

    sync();
}

std::vector<NfpPair> NfpWorker::pmapDeepNest(std::vector<NfpPair>& pairs) {
    std::vector<NfpPair> ret(pairs.size());

    // Cooperative abort/deadline (budget enforcement INSIDE a generation): skipped entries keep
    // their default state (null A/B/nfp, source 0) — the consumers below skip un-processed pairs
    // by checking `skipped`, so no bogus (0,0) cache doc is ever inserted for them.
    std::vector<char> done(pairs.size(), 0);

    if (UseParallel && pairs.size() > 1) {
        int n = static_cast<int>(pairs.size());
        int numThreads = std::min(maxThreads(), n);

        if (numThreads < 1)
            numThreads = 1;

        auto worker = [&](int threadId) {
            for (int i = threadId; i < n; i += numThreads) {
                if (aborted())
                    return;

                ret[i] = process(pairs[i]);
                done[i] = 1;
            }
        };

        std::vector<std::thread> threads;

        for (int t = 1; t < numThreads; t++) {
            threads.emplace_back(worker, t);
        }

        worker(0); // main thread does work too

        for (auto& t : threads)
            t.join();
    } else {
        for (size_t i = 0; i < pairs.size(); i++) {
            if (aborted())
                break;

            ret[i] = process(pairs[i]);
            done[i] = 1;
        }
    }

    // Mark skipped entries so consumers don't cache them: flag = A==B==nullptr AND nfp==nullptr AND
    // sources both -1 (impossible for a processed pair, whose sources are always kept).
    for (size_t i = 0; i < ret.size(); i++)
        if (!done[i]) {
            ret[i].Asource = -1;
            ret[i].Bsource = -1;
            ret[i].nfp = nullptr;
        }

    return ret;
}
