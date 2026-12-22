#include "dag/scheduler.hpp"
#include <iostream>
#include <random>
#include <stdexcept>
using namespace dag;
void require(bool b){if(!b)throw std::runtime_error("test failed");}
int main(){
    std::vector<Device> ds{{8,2}};
    std::vector<Task> ts{{2,4,0,{}},{3,4,0,{}},{1,8,0,{0,1}}};
    auto s=schedule(ts,ds);
    require(s.makespan==4);require(validate(ts,ds,s).empty());
    auto bad=s;bad.tasks[2].start=1;bad.tasks[2].end=2;require(!validate(ts,ds,bad).empty());
    bad=s;bad.tasks[0]={0,2,4};require(!validate(ts,ds,bad).empty());
    require(schedule({},ds).makespan==0);
    std::vector<Task> independent{{2,5,0,{}},{2,5,0,{}}};
    Schedule overload{{{0,0,2},{0,0,2}},2};
    require(!validate(independent,ds,overload).empty());
    std::vector<Device> single_slot{{20,1}};
    require(!validate(independent,single_slot,overload).empty());
    require(schedule(independent,single_slot).makespan==4);
    auto zero_mem=schedule({{2,0,0,{}},{1,0,0,{}}},{{0,2}});
    require(zero_mem.makespan==2);
    require(validate({{2,0,0,{}},{1,0,0,{}}},{{0,2}},zero_mem).empty());
    require(schedule({{2,8,1000000000,{}}},ds).makespan==1000000002);
    bool caught=false;try{schedule({{1,1,0,{1}},{1,1,0,{0}}},ds);}catch(const std::invalid_argument&){caught=true;}require(caught);
    caught=false;try{schedule({{1,9,0,{}}},ds);}catch(const std::invalid_argument&){caught=true;}require(caught);
    std::mt19937 rng(20261223);
    int wins=0,ties=0,losses=0;Tick base=0,critical=0;
    for(int trial=0;trial<300;++trial){
        std::vector<Device> dev{{10,2},{18,3}};
        std::vector<Task> tasks;
        for(std::size_t i=0;i<50;++i){
            Task t{1+Tick(rng()%20),1+Tick(rng()%18),Tick(rng()%30),{}};
            for(std::size_t j=0;j<i;++j)if(rng()%100<5)t.predecessors.push_back(j);
            tasks.push_back(t);
        }
        auto a=schedule(tasks,dev,Policy::fifo),b=schedule(tasks,dev,Policy::critical_path);
        require(validate(tasks,dev,a).empty());require(validate(tasks,dev,b).empty());
        wins+=b.makespan<a.makespan;ties+=b.makespan==a.makespan;losses+=b.makespan>a.makespan;
        base+=a.makespan;critical+=b.makespan;
    }
    std::cout<<"300 paired cases: "<<wins<<" wins, "<<ties<<" ties, "<<losses<<" losses\n";
    std::cout<<"makespan sum: "<<base<<" -> "<<critical<<"\n";
}
