#include "dag/scheduler.hpp"
#include <algorithm>
#include <limits>
#include <queue>
#include <stdexcept>
#include <tuple>

namespace dag {
namespace {
constexpr Tick inf = std::numeric_limits<Tick>::max();
struct Graph {
    std::vector<std::vector<std::size_t>> next;
    std::vector<std::size_t> degree, order;
    std::vector<Tick> rank;
};
Graph prepare(const std::vector<Task>& tasks, const std::vector<Device>& devices) {
    if (devices.empty()) throw std::invalid_argument("no devices");
    for (auto d : devices)
        if (!d.slots || d.memory < 0) throw std::invalid_argument("invalid device");
    Graph g;
    const auto n = tasks.size();
    g.next.resize(n); g.degree.resize(n); g.rank.resize(n);
    Tick total = 0, last = 0;
    for (std::size_t i=0; i<n; ++i) {
        const auto& t=tasks[i];
        if (t.duration<=0 || t.memory<0 || t.release<0) throw std::invalid_argument("invalid task");
        if (total>inf-t.duration) throw std::invalid_argument("time overflow");
        total+=t.duration; last=std::max(last,t.release);
        if (std::none_of(devices.begin(),devices.end(),[&](auto d){return d.memory>=t.memory;}))
            throw std::invalid_argument("task exceeds memory");
        auto p=t.predecessors;
        std::sort(p.begin(),p.end());
        if(std::adjacent_find(p.begin(),p.end())!=p.end()) throw std::invalid_argument("duplicate dependency");
        for(auto j:p) {
            if(j>=n) throw std::invalid_argument("invalid dependency");
            g.next[j].push_back(i); ++g.degree[i];
        }
    }
    if(last>=inf-total) throw std::invalid_argument("time overflow");
    auto degree=g.degree;
    std::queue<std::size_t> q;
    for(std::size_t i=0;i<n;++i) if(!degree[i]) q.push(i);
    while(!q.empty()) {
        auto i=q.front(); q.pop(); g.order.push_back(i);
        for(auto j:g.next[i]) if(!--degree[j]) q.push(j);
    }
    if(g.order.size()!=n) throw std::invalid_argument("cycle");
    for(auto it=g.order.rbegin();it!=g.order.rend();++it) {
        Tick tail=0;
        for(auto j:g.next[*it]) tail=std::max(tail,g.rank[j]);
        g.rank[*it]=tasks[*it].duration+tail;
    }
    return g;
}
}
Schedule schedule(const std::vector<Task>& tasks,const std::vector<Device>& devices,Policy policy) {
    auto g=prepare(tasks,devices);
    const auto n=tasks.size();
    Schedule out{std::vector<Placement>(n),0};
    std::vector<Tick> memory;
    std::vector<std::size_t> slots;
    for(auto d:devices){memory.push_back(d.memory);slots.push_back(d.slots);}
    using Event=std::pair<Tick,std::size_t>;
    std::priority_queue<Event,std::vector<Event>,std::greater<Event>> running, waiting;
    std::vector<std::size_t> ready;
    for(std::size_t i=0;i<n;++i) if(!g.degree[i]) waiting.emplace(tasks[i].release,i);
    Tick now=0; std::size_t done=0;
    while(done<n) {
        while(!running.empty() && running.top().first<=now) {
            auto i=running.top().second; running.pop();
            auto d=out.tasks[i].device;
            memory[d]+=tasks[i].memory; ++slots[d]; ++done;
            for(auto j:g.next[i]) if(!--g.degree[j]) waiting.emplace(tasks[j].release,j);
        }
        while(!waiting.empty() && waiting.top().first<=now) {
            ready.push_back(waiting.top().second); waiting.pop();
        }
        if(done==n) break;
        std::sort(ready.begin(),ready.end(),[&](auto a,auto b){
            if(policy==Policy::critical_path && g.rank[a]!=g.rank[b]) return g.rank[a]>g.rank[b];
            return std::tie(tasks[a].release,a)<std::tie(tasks[b].release,b);
        });
        std::vector<std::size_t> blocked;
        for(auto i:ready) {
            std::size_t best=devices.size();
            for(std::size_t d=0;d<devices.size();++d)
                if(slots[d] && memory[d]>=tasks[i].memory &&
                   (best==devices.size() || memory[d]<memory[best])) best=d;
            if(best==devices.size()){blocked.push_back(i);continue;}
            --slots[best]; memory[best]-=tasks[i].memory;
            out.tasks[i]={best,now,now+tasks[i].duration};
            running.emplace(out.tasks[i].end,i);
            out.makespan=std::max(out.makespan,out.tasks[i].end);
        }
        ready.swap(blocked);
        Tick next=inf;
        if(!running.empty()) next=std::min(next,running.top().first);
        if(!waiting.empty()) next=std::min(next,waiting.top().first);
        if(next==inf||next<=now) throw std::logic_error("scheduler stalled");
        now=next;
    }
    return out;
}
std::string validate(const std::vector<Task>& tasks,const std::vector<Device>& devices,const Schedule& result) {
    try { prepare(tasks,devices); } catch(const std::exception& e) {return e.what();}
    if(result.tasks.size()!=tasks.size()) return "wrong placement count";
    struct Edge{Tick time; bool start; Tick mem;};
    std::vector<std::vector<Edge>> events(devices.size());
    Tick end=0;
    for(std::size_t i=0;i<tasks.size();++i) {
        auto p=result.tasks[i]; const auto& t=tasks[i];
        if(p.device>=devices.size()||p.start<t.release||p.end<=p.start||p.end-p.start!=t.duration)return "invalid placement";
        for(auto j:t.predecessors)if(result.tasks[j].end>p.start)return "dependency violation";
        events[p.device].push_back({p.start,true,t.memory});
        events[p.device].push_back({p.end,false,t.memory});
        end=std::max(end,p.end);
    }
    if(end!=result.makespan)return "wrong makespan";
    for(std::size_t d=0;d<devices.size();++d) {
        auto& e=events[d];
        std::sort(e.begin(),e.end(),[](auto a,auto b){return std::tie(a.time,a.start)<std::tie(b.time,b.start);});
        Tick remain=devices[d].memory;std::size_t used=0;
        for(auto x:e) {
            if(x.start) {
                if(x.mem>remain||used==devices[d].slots)return "resource capacity exceeded";
                remain-=x.mem;++used;
            } else {
                if(!used||x.mem>devices[d].memory-remain)return "invalid release";
                remain+=x.mem;--used;
            }
        }
        if(used||remain!=devices[d].memory)return "resource leak";
    }
    return {};
}
}
