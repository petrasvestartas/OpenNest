#pragma once
#include "constructive.hpp"
#include "variant_sampling.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <numeric>
#include <random>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace constructive::detail {
// Local search over whole layouts, built on cheap greedy decodes.
//
// A layout is one placement sequence per sheet plus a pool of unplaced parts. A move edits one or
// two sequences (a pool part enters a sheet, a part changes sheet, two parts change places, a part
// moves within its sequence, a part is given another orientation or another packing corner). Each
// edited sheet keeps the placements before the edit and places the rest again in sequence order with
// the greedy rule: every allowed orientation is asked for its first position in the packing
// direction and the orientation whose bounding box ends nearest is kept. A part that no longer fits
// goes to the pool, and the pool is then offered to every sheet, largest part first. Sheets that a
// move does not touch keep their layout. Two memos save geometry work: "where does part P go on a
// sheet that holds exactly this set of placements", and "part P has no position on a sheet that
// holds at least this set" (obstacles only take room away).
//
// Objective (smaller is better), in sheet units. An incomplete layout costs its unplaced area (with
// area_first; otherwise its number of unplaced parts first). A complete layout on one sheet costs the
// used extent of that sheet; on several sheets it costs the sheets before the emptiest one plus the
// mean of fill and extent of the emptiest one. The search walks on the objective minus a weight
// times the sum of squared sheet fills, which prefers layouts that fill some sheets and empty
// others; layouts are handed to the caller by the objective alone.
//
// Published basis: decoding a sequence with a leftmost-lowest rule and searching the sequence with
// reinsertions and swaps is the method of Burke, Hellier, Kendall and Whitwell (Operations Research
// 54, 2006, and 58, 2010). The squared-fill term is the bin-packing fitness of Falkenauer (1996).
// The sheets, the pool, the partial re-decode and the memos are additions.
class LayoutSearch {
public:
    using Publish=std::function<void(const std::vector<Placement>&)>;
    struct Counters { long long moves=0,accepted=0,improved=0,queries=0,positions=0,memo_hits=0,certified=0,published=0,rejected_invalid=0,kicks=0,
                                 pool_queries=0,pool_positions=0,pool_found=0,failed=0; };
    struct Options {
        std::vector<int> directions{0}; // decode directions a sheet may use (bit 0 right, bit 1 top, bit 2 column-major)
        std::vector<int> corners;       // directions a single part may be given by a move; empty: none
        int variant_rule=0;             // orientation choice: 0 nearest far edge of the bounding box, 1 nearest near edge
        double temperature=0.25;        // start temperature, in mean part areas
        double cooling=40;              // start temperature / end temperature
        int patience=0;                 // moves without a new best before the search returns to the best layout; 0: automatic
        double square_weight=0.25;
        double earlier=0.35;            // chance that an entering part moves one more place towards the front
        double weight_insert=4,weight_relocate=2,weight_exchange=1.5,weight_reorder=1.5,weight_swap=1,
               weight_flip=0.25,weight_turn=1,weight_corner=0.5;
        double wish_turn=0,wish_corner=0; // chance that an entering part is given a random orientation / corner
        double kick=0;                  // >0: a stalled search continues from the best layout after one large random change
        double follow=0;                // chance that an entering part goes directly behind a part of the same shape, turned the same way
                                        // (off: against no rule it lost on 7 of 12 generated jobs and won on 1)
        bool certificates=true;
        bool corner_query=true;         // ask the geometry for the first position from the corners of the free region only
        int starts=3;                   // greedy start orders tried: area, length, area x length
        int start_rank=-1;              // >=0: start from this greedy order alone (0 area, 1 length, 2 area x length), whatever the constructions gave
        int hold=0;                     // >0: the `hold` highest-ranked parts that the start places are never given up by a move
        int force=0;                    // >0: a stalled search lets a waiting part enter among the first `force` places of a sheet, whatever
                                        // it displaces, and keeps it until the next stall (the entries are taken in the order of their cost)
    };

    LayoutSearch(const Problem& problem,const Config& config,Geometry& geometry,const std::vector<int>& quantities,
                 Stop stop,Publish publish,std::uint64_t seed,Options options)
        :problem_(problem),config_(config),geometry_(geometry),quantities_(quantities),stop_(std::move(stop)),
         publish_(std::move(publish)),rng_(seed),seed_(seed),options_(std::move(options)),
         sheet_area_(problem.width*problem.height) {
        if(options_.directions.empty())options_.directions.push_back(0);
        for(int& d:options_.directions)d=((d%8)+8)%8;
        for(int& d:options_.corners)d=((d%8)+8)%8;
        const std::size_t parts=quantities_.size();
        area_.assign(parts,0);
        std::vector<double> length(parts,0),slender(parts,0);
        for(std::size_t p=0;p<parts;++p) {
            const auto& own=geometry_.variants_for(static_cast<int>(p));
            if(own.empty())continue;
            area_[p]=geometry_.variants()[own.front()].area;
            total_area_+=area_[p]*quantities_[p];
            requested_+=quantities_[p];
            double longest=std::numeric_limits<double>::infinity(),shortest=longest;
            for(int vi:own) {
                const auto& b=geometry_.variants()[vi].bounds;
                const double w=b.max_x-b.min_x,h=b.max_y-b.min_y;
                longest=std::min(longest,std::max(w,h));shortest=std::min(shortest,std::min(w,h));
                if(fits_bounds(vi))fitting_[static_cast<int>(p)].push_back(vi);
            }
            length[p]=longest/std::max(problem.width,problem.height);
            slender[p]=longest/std::max(shortest,1e-12);
        }
        // Start orders: area, length (long and slender parts first), area times length.
        ranks_.assign(3,std::vector<double>(parts,0));
        for(std::size_t p=0;p<parts;++p) {
            const double a=area_[p]/sheet_area_;
            ranks_[0][p]=a;ranks_[1][p]=length[p]*(1+std::log1p(slender[p]));ranks_[2][p]=a*(1+length[p]);
        }
        rank_=&ranks_[0];
        // Parts of one shape: equal area and equal bounding box in the drawing orientation.
        twin_.assign(parts,-1);
        for(std::size_t p=0;p<parts;++p) {
            if(twin_[p]>=0||geometry_.variants_for(static_cast<int>(p)).empty())continue;
            twin_[p]=static_cast<int>(p);
            const auto& a=geometry_.variants()[geometry_.variants_for(static_cast<int>(p)).front()];
            for(std::size_t q=p+1;q<parts;++q) {
                if(twin_[q]>=0||geometry_.variants_for(static_cast<int>(q)).empty())continue;
                const auto& b=geometry_.variants()[geometry_.variants_for(static_cast<int>(q)).front()];
                const double tolerance=1e-9*std::max(problem.width,problem.height);
                if(std::abs(a.area-b.area)<=1e-9*std::max(a.area,b.area)
                   &&std::abs((a.bounds.max_x-a.bounds.min_x)-(b.bounds.max_x-b.bounds.min_x))<=tolerance
                   &&std::abs((a.bounds.max_y-a.bounds.min_y)-(b.bounds.max_y-b.bounds.min_y))<=tolerance)twin_[q]=static_cast<int>(p);
            }
        }
        max_sheets_=std::max(1,config.max_sheets);
        mean_part_=requested_>0?total_area_/requested_/sheet_area_:1;
        patience_=options_.patience>0?options_.patience:std::max(200,8*requested_);
    }
    const Counters& counters() const {return counters_;}
    bool started() const {return started_;}
    double best_objective() const {return top_objective_;}
    double best_area() const {return top_area_/sheet_area_;}
    int best_count() const {return top_count_;}

    // Start from a valid layout (placements in insertion order). Greedy constructions from the
    // empty layout are built too, and the best of all becomes the start.
    void start(const std::vector<Placement>& layout) {
        Layout given;
        std::vector<int> used(quantities_.size(),0);
        for(const auto& p:layout) {
            if(p.sheet<0||p.sheet>=max_sheets_||p.part<0||p.part>=static_cast<int>(quantities_.size()))continue;
            if(used[p.part]>=quantities_[p.part])continue;
            while(given.sheets.size()<=static_cast<std::size_t>(p.sheet))given.sheets.push_back(new_sheet(0));
            append(given.sheets[p.sheet],Item{p.part,-1,-1},p.variant,p.x,p.y);
            ++used[p.part];
        }
        const bool has_given=!layout.empty();
        for(std::size_t p=0;p<used.size();++p)for(int c=used[p];c<quantities_[p];++c)given.pool.push_back(static_cast<int>(p));
        refill(given);
        finish(given);
        current_=given;
        const std::vector<double>* chosen=rank_;
        bool first=true;
        const bool forced=options_.start_rank>=0&&options_.start_rank<static_cast<int>(ranks_.size());
        for(int r=0;r<(forced?static_cast<int>(ranks_.size()):std::min(options_.starts,static_cast<int>(ranks_.size())));++r)
            for(std::size_t d=0;d<options_.directions.size()&&!stop_();++d) {
                if(forced&&r!=options_.start_rank)continue;
                Layout greedy;
                rank_=&ranks_[static_cast<std::size_t>(r)];first_direction_=d;
                for(std::size_t p=0;p<quantities_.size();++p)for(int c=0;c<quantities_[p];++c)greedy.pool.push_back(static_cast<int>(p));
                refill(greedy);
                finish(greedy);
                if(((!has_given||forced)&&first)||greedy.energy<current_.energy){current_=greedy;chosen=rank_;}
                first=false;
            }
        rank_=chosen;first_direction_=0;
        // Holds: a held part may not have more copies waiting in the pool than its limit.
        const int free_limit=std::numeric_limits<int>::max();
        limit_.assign(quantities_.size(),free_limit);base_limit_=limit_;waiting_.assign(quantities_.size(),0);holding_=false;
        if(options_.hold>0) {
            std::vector<int> order(quantities_.size());
            std::iota(order.begin(),order.end(),0);
            std::stable_sort(order.begin(),order.end(),[&](int a,int b){return (*rank_)[a]>(*rank_)[b];});
            std::vector<int> out(quantities_.size(),0);
            for(int part:current_.pool)++out[static_cast<std::size_t>(part)];
            for(std::size_t i=0;i<order.size()&&i<static_cast<std::size_t>(options_.hold);++i) {
                const std::size_t q=static_cast<std::size_t>(order[i]);
                if(out[q]<quantities_[q]){limit_[q]=out[q];holding_=true;}
            }
            base_limit_=limit_;
        }
        best_=current_;entries_listed_=false;
        started_=true;
        consider(current_);
    }

    // `moves` neighbourhood evaluations at the temperature that belongs to `progress` in [0,1],
    // the consumed share of the whole budget.
    void run(int moves,double progress) {
        if(!started_)return;
        const double start_temperature=options_.temperature*mean_part_;
        const double temperature=start_temperature*std::pow(1/std::max(1.,options_.cooling),std::min(1.,std::max(0.,progress)));
        std::uniform_real_distribution<double> unit(0,1);
        for(int m=0;m<moves&&!stop_();++m) {
            Layout candidate=current_;
            if(!mutate(candidate))continue;
            if(stop_())break;
            finish(candidate);
            ++counters_.moves;
            const bool lost=gives_up(candidate);
            const double delta=candidate.energy-current_.energy;
            if(!lost&&(delta<=0||unit(rng_)<std::exp(-delta/temperature))) {
                ++counters_.accepted;
                current_=std::move(candidate);
                consider(current_);
                if(current_.energy<best_.energy-1e-12) {best_=current_;since_best_=0;entries_listed_=false;}
            }
            if(++since_best_>=patience_) {
                current_=best_;since_best_=0;
                release();
                if(options_.kick>0){kick(current_);consider(current_);}
                else if(options_.force>0&&!current_.pool.empty()&&!stop_()){force(current_);consider(current_);}
            }
        }
    }

private:
    struct Key { std::uint64_t a=0,b=0; bool operator==(const Key& o) const {return a==o.a&&b==o.b;} };
    struct KeyHash { std::size_t operator()(const Key& k) const {return static_cast<std::size_t>(k.a^(k.b*0x9e3779b97f4a7c15ULL));} };
    struct Item { int part=0,variant=-1,direction=-1; }; // variant, direction: -1 leaves the choice to the greedy rule / the sheet
    struct Sheet {
        std::vector<Placement> placed; std::vector<Item> items; std::vector<Key> prefix; // prefix[i]: hash of the first i+1 placements
        double area=0; Key hash; int direction=0;
    };
    struct Layout { std::vector<Sheet> sheets; std::vector<int> pool; double energy=0,objective=0,area=0; bool complete=false; int count=0; };
    struct Entry { bool found=false; int variant=0; double x=0,y=0; };

    static std::uint64_t mix(std::uint64_t x) {
        x+=0x9e3779b97f4a7c15ULL;x=(x^(x>>30))*0xbf58476d1ce4e5b9ULL;x=(x^(x>>27))*0x94d049bb133111ebULL;return x^(x>>31);
    }
    static std::uint64_t bits(double v) {std::uint64_t u;std::memcpy(&u,&v,sizeof u);return u;}
    static Key tagged(Key state,std::uint64_t tag) {return {state.a+mix(tag),state.b^mix(tag+0x1234567)};}
    Sheet new_sheet(std::size_t index) const {Sheet s;s.direction=options_.directions[index%options_.directions.size()];return s;}
    void append(Sheet& sheet,const Item& item,int variant,double x,double y) const {
        sheet.placed.push_back({item.part,0,0,variant,x,y});
        sheet.items.push_back(item);
        sheet.area+=area_[item.part];
        // Order-independent: the answer of a position query depends on the set of obstacles only.
        const std::uint64_t h=mix(mix(mix(static_cast<std::uint64_t>(variant))^bits(x))^bits(y));
        sheet.hash.a+=h;sheet.hash.b+=mix(h^0x5851f42d4c957f2dULL);
        sheet.prefix.push_back(sheet.hash);
    }
    bool fits_bounds(int vi) const {
        const auto& b=geometry_.variants()[vi].bounds;
        return b.max_x-b.min_x<=problem_.width+1e-9&&b.max_y-b.min_y<=problem_.height+1e-9;
    }
    const std::vector<int>& fitting(int part) {return fitting_[part];}
    // Greedy rule for one item on a set of placements, remembered per (set, part, direction, wish).
    Entry query(const std::vector<Placement>& placed,Key state,const Item& item,int sheet_direction) {
        const int direction=item.direction>=0?item.direction:sheet_direction;
        const Key key=tagged(state,(static_cast<std::uint64_t>(item.part)*16+static_cast<std::uint64_t>(direction))*4096
                                   +static_cast<std::uint64_t>(item.variant+1));
        const auto known=memo_.find(key);
        if(known!=memo_.end()) {++counters_.memo_hits;return known->second;}
        Entry entry;
        std::vector<int> order;
        if(item.variant>=0)order.push_back(item.variant);
        else order=variant_order(fitting(item.part),config_.variant_limit,0,seed_);
        const std::size_t sampled=std::min(order.size(),static_cast<std::size_t>(config_.variant_limit));
        const bool columns=(direction&4)!=0;
        // The far edge of a placed box lies at least one box length from the near sheet edge, so
        // orientations are asked shortest first and one that cannot end nearer is not asked at all.
        const auto reach=[&](int vi){const auto& b=geometry_.variants()[vi].bounds;return columns?b.max_x-b.min_x:b.max_y-b.min_y;};
        if(options_.variant_rule==0) {
            const auto shorter=[&](int a,int b){return reach(a)<reach(b);};
            std::stable_sort(order.begin(),order.begin()+static_cast<std::ptrdiff_t>(sampled),shorter);
            std::stable_sort(order.begin()+static_cast<std::ptrdiff_t>(sampled),order.end(),shorter);
        }
        double best[4]={0,0,0,0};
        ++counters_.queries;
        if(in_refill_)++counters_.pool_queries;
        for(std::size_t index=0;index<order.size();++index) {
            if(index==sampled&&entry.found)break;
            const int vi=order[index];
            if(entry.found&&options_.variant_rule==0&&reach(vi)>best[0]+1e-9)continue;
            ++counters_.positions;
            if(in_refill_)++counters_.pool_positions;
            const auto positions=geometry_.positions(vi,placed,0,direction|(options_.corner_query?8:0),1,stop_);
            if(stop_())return {}; // an interrupted query proves nothing: no memo entry
            if(positions.empty())continue;
            const auto& b=geometry_.variants()[vi].bounds;
            const Point p=positions.front();
            // Distances of the placed bounding box from the two edges the direction packs towards:
            // near and far edge along the main axis (rows: y, columns: x) and along the other axis.
            const double x0=(direction&1)?problem_.width-(p.x+b.max_x):p.x+b.min_x;
            const double y0=(direction&2)?problem_.height-(p.y+b.max_y):p.y+b.min_y;
            const double x1=(direction&1)?problem_.width-(p.x+b.min_x):p.x+b.max_x;
            const double y1=(direction&2)?problem_.height-(p.y+b.min_y):p.y+b.max_y;
            const double m0=columns?x0:y0,m1=columns?x1:y1,s0=columns?y0:x0,s1=columns?y1:x1;
            double candidate[4]={m1,s0,m0,s1};
            if(options_.variant_rule==1){candidate[0]=m0;candidate[1]=s0;candidate[2]=m1;candidate[3]=s1;}
            if(!entry.found||std::lexicographical_compare(candidate,candidate+4,best,best+4)) {
                entry={true,vi,p.x,p.y};
                std::copy(candidate,candidate+4,best);
            }
        }
        // A wished orientation that has no position gives way to the free choice.
        if(!entry.found&&item.variant>=0) {
            entry=query(placed,state,Item{item.part,-1,item.direction},sheet_direction);
            if(stop_())return {};
        }
        if(!entry.found)++counters_.failed;
        else if(in_refill_)++counters_.pool_found;
        if(memo_.size()>=memo_capacity_)memo_.clear();
        memo_.emplace(key,entry);
        return entry;
    }
    // True when the part is known to have no position on a subset of what the sheet holds.
    bool certified(const Sheet& sheet,int part,std::size_t upto) const {
        if(!options_.certificates||failures_.empty())return false;
        const std::uint64_t tag=static_cast<std::uint64_t>(part);
        if(failures_.count(tagged(Key{},tag)))return true;
        for(std::size_t i=0;i<upto&&i<sheet.prefix.size();++i)if(failures_.count(tagged(sheet.prefix[i],tag)))return true;
        return false;
    }
    // Smallest number of leading placements (up to `upto`) on which the part is known to fail.
    std::size_t first_certified(const Sheet& sheet,int part,std::size_t upto) const {
        const std::size_t none=std::numeric_limits<std::size_t>::max();
        if(!options_.certificates||failures_.empty())return none;
        const std::uint64_t tag=static_cast<std::uint64_t>(part);
        if(failures_.count(tagged(Key{},tag)))return 0;
        for(std::size_t i=0;i<upto&&i<sheet.prefix.size();++i)if(failures_.count(tagged(sheet.prefix[i],tag)))return i+1;
        return none;
    }
    void certify(Key state,int part) {
        if(!options_.certificates)return;
        if(failures_.size()>=memo_capacity_)failures_.clear();
        failures_.insert(tagged(state,static_cast<std::uint64_t>(part)));
    }
    bool place(Sheet& sheet,const Item& item) {
        if(area_[item.part]>sheet_area_-sheet.area+sheet_area_*1e-10)return false;
        if(certified(sheet,item.part,sheet.prefix.size())){++counters_.certified;return false;}
        const Entry entry=query(sheet.placed,sheet.hash,item,sheet.direction);
        if(!entry.found) {
            if(!stop_())certify(sheet.hash,item.part);
            return false;
        }
        append(sheet,item,entry.variant,entry.x,entry.y);
        return true;
    }
    // Keep the first `keep` placements of a sheet and place `sequence[keep..]` again in order.
    void rebuild(Layout& layout,std::size_t s,const std::vector<Item>& sequence,std::size_t keep) {
        Sheet old=std::move(layout.sheets[s]);
        Sheet fresh;fresh.direction=old.direction;
        for(std::size_t i=0;i<keep&&i<old.placed.size();++i)
            append(fresh,old.items[i],old.placed[i].variant,old.placed[i].x,old.placed[i].y);
        for(std::size_t i=keep;i<sequence.size();++i)if(!place(fresh,sequence[i]))layout.pool.push_back(sequence[i].part);
        layout.sheets[s]=std::move(fresh);
    }
    // Number of leading placements that rank at least as high as `part`.
    std::size_t rank_position(const Sheet& sheet,int part) const {
        std::size_t position=0;
        while(position<sheet.items.size()&&(*rank_)[sheet.items[position].part]>=(*rank_)[part])++position;
        return position;
    }
    // Offer the pool to the sheets, highest rank first and fullest sheet first; open another
    // sheet while the stock allows.
    void refill(Layout& layout) {
        if(layout.pool.empty())return;
        in_refill_=true;
        std::stable_sort(layout.pool.begin(),layout.pool.end(),[&](int a,int b){return (*rank_)[a]>(*rank_)[b];});
        std::vector<int> rest;
        std::vector<std::size_t> order;
        for(int part:layout.pool) {
            order.resize(layout.sheets.size());
            std::iota(order.begin(),order.end(),0);
            std::stable_sort(order.begin(),order.end(),[&](std::size_t a,std::size_t b){return layout.sheets[a].area>layout.sheets[b].area;});
            bool done=false;
            for(std::size_t s:order) {
                Sheet& sheet=layout.sheets[s];
                const std::size_t before=sheet.placed.size();
                const bool known=area_[part]>sheet_area_-sheet.area+sheet_area_*1e-10||certified(sheet,part,before);
                if(place(sheet,Item{part,-1,-1})){done=true;break;}
                if(known||stop_()||!options_.certificates)continue;
                // A fresh failure on the full sheet. Ask once whether the part already fails among the
                // placements that rank above it: that answer outlives most later moves on this sheet.
                const std::size_t leading=rank_position(sheet,part);
                if(leading<before) {
                    const std::vector<Placement> head(sheet.placed.begin(),sheet.placed.begin()+static_cast<std::ptrdiff_t>(leading));
                    const Key state=leading?sheet.prefix[leading-1]:Key{};
                    if(!query(head,state,Item{part,-1,-1},sheet.direction).found&&!stop_())certify(state,part);
                }
            }
            if(!done&&layout.sheets.size()<static_cast<std::size_t>(max_sheets_)) {
                Sheet sheet=new_sheet(first_direction_+layout.sheets.size());
                if(place(sheet,Item{part,-1,-1})){layout.sheets.push_back(std::move(sheet));done=true;}
            }
            if(!done)rest.push_back(part);
        }
        layout.pool=std::move(rest);
        in_refill_=false;
    }
    double extent(const Sheet& sheet) const {
        double xmax=0,ymax=0;
        for(const auto& p:sheet.placed) {
            const auto& b=geometry_.variants()[p.variant].bounds;
            xmax=std::max(xmax,p.x+b.max_x);ymax=std::max(ymax,p.y+b.max_y);
        }
        const double x=xmax/problem_.width,y=ymax/problem_.height;
        if(config_.pack_axis==1)return x;
        if(config_.pack_axis==2)return y;
        return std::min(x,y);
    }
    void finish(Layout& layout) const {
        layout.sheets.erase(std::remove_if(layout.sheets.begin(),layout.sheets.end(),
            [](const Sheet& s){return s.placed.empty();}),layout.sheets.end());
        layout.area=0;layout.count=0;double squares=0;
        for(const auto& sheet:layout.sheets) {
            layout.area+=sheet.area;layout.count+=static_cast<int>(sheet.placed.size());
            squares+=(sheet.area/sheet_area_)*(sheet.area/sheet_area_);
        }
        layout.complete=layout.pool.empty();
        const std::size_t k=layout.sheets.size();
        if(layout.complete) {
            if(k==0)layout.objective=0;
            else if(k==1)layout.objective=extent(layout.sheets.front());
            else {
                double emptiest=std::numeric_limits<double>::infinity();
                for(const auto& sheet:layout.sheets)emptiest=std::min(emptiest,0.5*(sheet.area/sheet_area_+extent(sheet)));
                layout.objective=static_cast<double>(k-1)+emptiest;
            }
        } else {
            const double unplaced_area=(total_area_-layout.area)/sheet_area_;
            const double unplaced_count=static_cast<double>(layout.pool.size());
            layout.objective=max_sheets_+1+(config_.area_first?unplaced_area+1e-3*unplaced_count
                :unplaced_count*(total_area_/sheet_area_+1)+unplaced_area);
        }
        layout.energy=layout.objective-(k>1?options_.square_weight*squares:0);
    }
    static std::vector<Item> items_of(const Sheet& sheet) {return sheet.items;}
    // Random placed part, weighted towards large ones (they decide what else fits).
    bool pick(const Layout& layout,std::size_t& s,std::size_t& i) {
        double total=0;
        for(const auto& sheet:layout.sheets)for(const auto& p:sheet.placed)total+=std::sqrt(area_[p.part]);
        if(!(total>0))return false;
        std::uniform_real_distribution<double> unit(0,total);
        double r=unit(rng_);
        for(s=0;s<layout.sheets.size();++s)for(i=0;i<layout.sheets[s].placed.size();++i) {
            r-=std::sqrt(area_[layout.sheets[s].placed[i].part]);
            if(r<=0)return true;
        }
        for(s=layout.sheets.size();s-->0;)if(!layout.sheets[s].placed.empty()){i=layout.sheets[s].placed.size()-1;return true;}
        return false;
    }
    // Entry place of a part in the sequence of a sheet: where it ranks, sometimes earlier. A sheet
    // whose higher-ranked placements already exclude the part is entered before one of them.
    std::size_t entry_position(const Sheet& sheet,int part,Item* item=nullptr) {
        std::uniform_real_distribution<double> unit(0,1);
        if(item&&options_.follow>0&&unit(rng_)<options_.follow) {
            // Behind a part of the same shape and turned the same way, the two can lie side by side.
            std::vector<std::size_t> twins;
            for(std::size_t i=0;i<sheet.items.size();++i)if(twin_[sheet.items[i].part]==twin_[part])twins.push_back(i);
            if(!twins.empty()) {
                const std::size_t i=twins[rng_()%twins.size()];
                const auto& placed=geometry_.variants()[sheet.placed[i].variant];
                for(int vi:fitting(part)) {
                    const auto& own=geometry_.variants()[vi];
                    if(own.mirrored==placed.mirrored&&std::abs(std::remainder(own.angle-placed.angle,6.283185307179586))<1e-9){item->variant=vi;break;}
                }
                item->direction=sheet.items[i].direction;
                return i+1;
            }
        }
        std::size_t position=rank_position(sheet,part);
        const std::size_t blocked=first_certified(sheet,part,position);
        if(blocked!=std::numeric_limits<std::size_t>::max()&&blocked>0)position=rng_()%blocked;
        while(position>0&&unit(rng_)<options_.earlier)--position;
        return position;
    }
    // An entering part: mostly left to the greedy rule, sometimes with a random orientation or corner.
    Item entering(int part) {
        Item item{part,-1,-1};
        std::uniform_real_distribution<double> unit(0,1);
        const auto& allowed=fitting(part);
        if(allowed.size()>1&&unit(rng_)<options_.wish_turn)item.variant=allowed[rng_()%allowed.size()];
        if(options_.corners.size()>1&&unit(rng_)<options_.wish_corner)item.direction=options_.corners[rng_()%options_.corners.size()];
        return item;
    }
    // Index of one of the three highest-ranked placements of a sheet.
    std::size_t leading_item(const Sheet& sheet) {
        std::vector<std::size_t> order(sheet.items.size());
        std::iota(order.begin(),order.end(),0);
        std::stable_sort(order.begin(),order.end(),[&](std::size_t a,std::size_t b){return area_[sheet.items[a].part]>area_[sheet.items[b].part];});
        return order[rng_()%std::min<std::size_t>(3,order.size())];
    }
    // Forced entry. A part that the search keeps leaving out enters near the front of a sheet,
    // where the parts placed after it must make room. All such entries of the largest waiting
    // parts into the best layout are tried once and listed by what they cost; each stall takes
    // the next one as it comes and holds the part (no move may give it up) until the next stall.
    void release() {
        if(!holding_)return;
        limit_=base_limit_;
        holding_=false;
        for(int l:limit_)if(l!=std::numeric_limits<int>::max()){holding_=true;break;}
    }
    // True when a held part has more copies waiting in the pool than its limit allows.
    bool gives_up(const Layout& layout) {
        if(!holding_)return false;
        std::fill(waiting_.begin(),waiting_.end(),0);
        for(int part:layout.pool)if(++waiting_[static_cast<std::size_t>(part)]>limit_[static_cast<std::size_t>(part)])return true;
        return false;
    }
    // One waiting copy of `part` enters sheet `s` at place `at`. False when it has no position
    // there, when a held part had to leave for it, or when the search was stopped.
    bool enter(Layout& layout,int part,std::size_t s,std::size_t at) {
        const auto before=std::count(layout.pool.begin(),layout.pool.end(),part);
        layout.pool.erase(std::find(layout.pool.begin(),layout.pool.end(),part));
        auto sequence=items_of(layout.sheets[s]);
        sequence.insert(sequence.begin()+static_cast<std::ptrdiff_t>(at),Item{part,-1,-1});
        rebuild(layout,s,sequence,at);
        if(std::count(layout.pool.begin(),layout.pool.end(),part)>=before)return false;
        refill(layout);
        if(stop_())return false;
        finish(layout);
        return !gives_up(layout);
    }
    void force(Layout& layout) {
        if(!entries_listed_) {
            entries_.clear();entry_next_=0;
            std::vector<int> waiting=layout.pool;
            std::sort(waiting.begin(),waiting.end(),[&](int a,int b){return area_[a]!=area_[b]?area_[a]>area_[b]:a<b;});
            waiting.erase(std::unique(waiting.begin(),waiting.end()),waiting.end()); // copies of a part are neighbours now
            if(waiting.size()>3)waiting.resize(3);
            for(int part:waiting)
                for(std::size_t s=0;s<layout.sheets.size();++s) {
                    const std::size_t last=std::min(layout.sheets[s].items.size(),static_cast<std::size_t>(options_.force));
                    for(std::size_t at=0;at<=last;++at) {
                        Layout candidate=layout;
                        if(enter(candidate,part,s,at))entries_.push_back({part,s,at,candidate.energy});
                        if(stop_())return; // an interrupted list is not kept
                    }
                }
            std::stable_sort(entries_.begin(),entries_.end(),[](const Forced& a,const Forced& b){return a.energy<b.energy;});
            entries_listed_=true;
        }
        if(entries_.empty())return;
        const Forced entry=entries_[entry_next_++%entries_.size()];
        const auto before=std::count(layout.pool.begin(),layout.pool.end(),entry.part);
        Layout candidate=layout;
        if(!enter(candidate,entry.part,entry.sheet,entry.at))return;
        layout=std::move(candidate);
        limit_[static_cast<std::size_t>(entry.part)]=std::min(limit_[static_cast<std::size_t>(entry.part)],static_cast<int>(before)-1);
        holding_=true;
        ++counters_.kicks;
    }
    // One large random change, accepted as it comes: the way out of a layout that no small move improves.
    void kick(Layout& layout) {
        const std::size_t n=layout.sheets.size();
        if(n==0)return;
        std::uniform_real_distribution<double> unit(0,1);
        const double roll=unit(rng_);
        if(!layout.pool.empty()&&(roll<0.4||n==1)) {
            // A pool part enters near the front of a sheet.
            double sum=0;
            for(int part:layout.pool)sum+=area_[part];
            double r=unit(rng_)*sum;std::size_t chosen=layout.pool.size()-1;
            for(std::size_t k=0;k<layout.pool.size();++k){r-=area_[layout.pool[k]];if(r<=0){chosen=k;break;}}
            const int part=layout.pool[chosen];
            layout.pool.erase(layout.pool.begin()+static_cast<std::ptrdiff_t>(chosen));
            const std::size_t s=rng_()%n;
            auto sequence=layout.sheets[s].items;
            const std::size_t position=rng_()%(std::min<std::size_t>(2,sequence.size())+1);
            sequence.insert(sequence.begin()+static_cast<std::ptrdiff_t>(position),entering(part));
            rebuild(layout,s,sequence,position);
        } else if(n>1&&roll<0.8) {
            // Two leading parts of different sheets change places.
            const std::size_t s=rng_()%n;std::size_t t=rng_()%(n-1);if(t>=s)++t;
            const std::size_t i=leading_item(layout.sheets[s]),j=leading_item(layout.sheets[t]);
            auto a=layout.sheets[s].items,b=layout.sheets[t].items;
            const int pa=a[i].part,pb=b[j].part;
            if(pa!=pb){a[i]=entering(pb);b[j]=entering(pa);rebuild(layout,s,a,i);rebuild(layout,t,b,j);}
        } else if(n>1) {
            // A leading part moves to the front of another sheet.
            const std::size_t s=rng_()%n;std::size_t t=rng_()%(n-1);if(t>=s)++t;
            const std::size_t i=leading_item(layout.sheets[s]);
            auto from=layout.sheets[s].items,to=layout.sheets[t].items;
            const int part=from[i].part;
            from.erase(from.begin()+static_cast<std::ptrdiff_t>(i));
            const std::size_t position=rng_()%(std::min<std::size_t>(2,to.size())+1);
            to.insert(to.begin()+static_cast<std::ptrdiff_t>(position),entering(part));
            rebuild(layout,s,from,i);rebuild(layout,t,to,position);
        } else {
            // One sheet: a leading part moves to the front of the sequence in a random orientation.
            const std::size_t i=leading_item(layout.sheets[0]);
            auto sequence=layout.sheets[0].items;
            const Item item=entering(sequence[i].part);
            sequence.erase(sequence.begin()+static_cast<std::ptrdiff_t>(i));
            sequence.insert(sequence.begin(),item);
            rebuild(layout,0,sequence,0);
        }
        refill(layout);
        finish(layout);
        ++counters_.kicks;
    }
    bool mutate(Layout& layout) {
        std::uniform_real_distribution<double> unit(0,1);
        const std::size_t n=layout.sheets.size();
        if(n==0)return false;
        const double weights[8]={
            layout.pool.empty()?0:options_.weight_insert,
            n>1?options_.weight_relocate:0,
            n>1?options_.weight_exchange:0,
            options_.weight_reorder,
            options_.weight_swap,
            options_.directions.size()>1?options_.weight_flip:0,
            options_.weight_turn,
            options_.corners.size()>1?options_.weight_corner:0};
        double total=0;for(double w:weights)total+=w;
        double roll=unit(rng_)*total;int move=0;
        for(;move<7;++move){roll-=weights[move];if(roll<0)break;}
        while(move>0&&weights[move]<=0)--move; // guard against rounding at the upper end
        if(weights[move]<=0)return false;
        switch(move) {
        case 0: { // a pool part enters a sheet; what no longer fits behind it leaves
            double sum=0;
            for(int part:layout.pool)sum+=area_[part];
            double r=unit(rng_)*sum;std::size_t chosen=layout.pool.size()-1;
            for(std::size_t k=0;k<layout.pool.size();++k){r-=area_[layout.pool[k]];if(r<=0){chosen=k;break;}}
            const int part=layout.pool[chosen];
            layout.pool.erase(layout.pool.begin()+static_cast<std::ptrdiff_t>(chosen));
            // Sheets with more free room are tried more often.
            double room=0;
            for(const auto& sheet:layout.sheets)room+=std::max(0.05,1-sheet.area/sheet_area_);
            double pickroom=unit(rng_)*room;std::size_t s=n-1;
            for(std::size_t k=0;k<n;++k){pickroom-=std::max(0.05,1-layout.sheets[k].area/sheet_area_);if(pickroom<=0){s=k;break;}}
            auto sequence=items_of(layout.sheets[s]);
            Item item=entering(part);
            const std::size_t position=entry_position(layout.sheets[s],part,&item);
            sequence.insert(sequence.begin()+static_cast<std::ptrdiff_t>(position),item);
            rebuild(layout,s,sequence,position);
            break; }
        case 1: { // a part changes sheet
            std::size_t s,i;if(!pick(layout,s,i))return false;
            std::size_t t=rng_()%(n-1);if(t>=s)++t;
            const int part=layout.sheets[s].items[i].part;
            auto from=items_of(layout.sheets[s]);from.erase(from.begin()+static_cast<std::ptrdiff_t>(i));
            auto to=items_of(layout.sheets[t]);
            Item item=entering(part);
            const std::size_t position=entry_position(layout.sheets[t],part,&item);
            to.insert(to.begin()+static_cast<std::ptrdiff_t>(position),item);
            rebuild(layout,s,from,i);
            rebuild(layout,t,to,position);
            break; }
        case 2: { // two parts on different sheets change places
            std::size_t s,i,t,j;if(!pick(layout,s,i)||!pick(layout,t,j)||s==t)return false;
            auto a=items_of(layout.sheets[s]),b=items_of(layout.sheets[t]);
            if(a[i].part==b[j].part)return false;
            const int pa=a[i].part,pb=b[j].part;
            a[i]=entering(pb);b[j]=entering(pa);
            rebuild(layout,s,a,i);
            rebuild(layout,t,b,j);
            break; }
        case 3: { // a part moves to another place in its own sequence
            std::size_t s,i;if(!pick(layout,s,i))return false;
            auto sequence=items_of(layout.sheets[s]);
            if(sequence.size()<2)return false;
            std::size_t position=rng_()%(sequence.size()-1);if(position>=i)++position;
            const Item item=sequence[i];
            sequence.erase(sequence.begin()+static_cast<std::ptrdiff_t>(i));
            sequence.insert(sequence.begin()+static_cast<std::ptrdiff_t>(position),item);
            rebuild(layout,s,sequence,std::min(i,position));
            break; }
        case 4: { // two parts of one sheet change places
            std::size_t s,i;if(!pick(layout,s,i))return false;
            auto sequence=items_of(layout.sheets[s]);
            if(sequence.size()<2)return false;
            std::size_t j=rng_()%(sequence.size()-1);if(j>=i)++j;
            if(sequence[i].part==sequence[j].part)return false;
            std::swap(sequence[i],sequence[j]);
            rebuild(layout,s,sequence,std::min(i,j));
            break; }
        case 5: { // a sheet is decoded in another direction
            const std::size_t s=rng_()%n;
            auto sequence=items_of(layout.sheets[s]);
            int direction=layout.sheets[s].direction;
            for(int attempt=0;attempt<8&&direction==layout.sheets[s].direction;++attempt)
                direction=options_.directions[rng_()%options_.directions.size()];
            if(direction==layout.sheets[s].direction)return false;
            layout.sheets[s].direction=direction;
            rebuild(layout,s,sequence,0);
            break; }
        case 6: { // a part is given another orientation
            std::size_t s,i;if(!pick(layout,s,i))return false;
            auto sequence=items_of(layout.sheets[s]);
            const auto& allowed=fitting(sequence[i].part);
            if(allowed.size()<2)return false;
            const int current=layout.sheets[s].placed[i].variant;
            int wish=current;
            for(int attempt=0;attempt<8&&wish==current;++attempt)wish=allowed[rng_()%allowed.size()];
            if(wish==current)return false;
            sequence[i].variant=wish;
            rebuild(layout,s,sequence,i);
            break; }
        default: { // a part is packed towards another corner
            std::size_t s,i;if(!pick(layout,s,i))return false;
            auto sequence=items_of(layout.sheets[s]);
            const int current=sequence[i].direction>=0?sequence[i].direction:layout.sheets[s].direction;
            int wish=current;
            for(int attempt=0;attempt<8&&wish==current;++attempt)wish=options_.corners[rng_()%options_.corners.size()];
            if(wish==current)return false;
            sequence[i].direction=wish;
            rebuild(layout,s,sequence,i);
            break; }
        }
        refill(layout);
        return true;
    }
    // Hand a layout to the caller when it beats everything handed over so far.
    void consider(const Layout& layout) {
        if(offered_&&!(layout.objective<top_objective_-1e-12))return;
        if(!offer(layout))return;
        offered_=true;top_objective_=layout.objective;top_area_=layout.area;top_count_=layout.count;
        ++counters_.improved;
    }
    // Check a layout with the exact test and publish it. A memo answer is trusted during the
    // search; nothing reaches the caller without this check.
    bool offer(const Layout& layout) {
        std::vector<Placement> out;
        std::vector<int> copy(quantities_.size(),0);
        std::vector<std::size_t> order(layout.sheets.size());
        std::iota(order.begin(),order.end(),0);
        if(layout.complete&&order.size()>1) {
            // Identical stock: the sheet with the largest remnant goes last.
            std::size_t shortest=0;
            for(std::size_t s=1;s<order.size();++s)if(extent(layout.sheets[s])<extent(layout.sheets[shortest]))shortest=s;
            order.erase(order.begin()+static_cast<std::ptrdiff_t>(shortest));order.push_back(shortest);
        }
        for(std::size_t k=0;k<order.size();++k) {
            std::vector<Placement> previous;
            for(const auto& p:layout.sheets[order[k]].placed) {
                if(copy[p.part]>=quantities_[p.part]||!geometry_.valid(p.variant,{p.x,p.y},previous,0)) {
                    ++counters_.rejected_invalid;memo_.clear();return false;
                }
                previous.push_back(p);
                out.push_back({p.part,copy[p.part]++,static_cast<int>(k),p.variant,p.x,p.y});
            }
        }
        ++counters_.published;
        publish_(out);
        return true;
    }

    const Problem& problem_;
    const Config& config_;
    Geometry& geometry_;
    const std::vector<int>& quantities_;
    Stop stop_;
    Publish publish_;
    std::mt19937_64 rng_;
    std::uint64_t seed_;
    Options options_;
    double sheet_area_,total_area_=0,mean_part_=1;
    int requested_=0,max_sheets_=1,since_best_=0,patience_=200;
    std::size_t first_direction_=0,entry_next_=0;
    struct Forced { int part; std::size_t sheet,at; double energy; };
    std::vector<Forced> entries_; // forced entries into best_, cheapest first
    bool entries_listed_=false;
    bool started_=false,offered_=false,in_refill_=false,holding_=false;
    std::vector<int> limit_,base_limit_,waiting_; // pool copies a held part may have; per part
    double top_objective_=0,top_area_=0;
    int top_count_=0;
    std::vector<double> area_;
    std::vector<int> twin_; // smallest part index of the same shape
    std::vector<std::vector<double>> ranks_;
    const std::vector<double>* rank_=nullptr;
    std::unordered_map<int,std::vector<int>> fitting_;
    std::unordered_map<Key,Entry,KeyHash> memo_;
    std::unordered_set<Key,KeyHash> failures_;
    std::size_t memo_capacity_=1000000;
    Layout current_,best_;
    Counters counters_;
};
}
