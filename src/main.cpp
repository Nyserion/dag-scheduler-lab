#include "dag/scheduler.hpp"
#include <iostream>
#include <stdexcept>
#include <string>
int main(int argc,char** argv){
    try {
        dag::Policy p=dag::Policy::critical_path;
        if(argc==2 && std::string(argv[1])=="fifo")p=dag::Policy::fifo;
        else if(argc>2||(argc==2 && std::string(argv[1])!="critical"))throw std::invalid_argument("usage: dag-schedule [fifo|critical]");
        dag::Tick n,k;
        if(!(std::cin>>n>>k)||n<0||k<=0||n>100000||k>10000)throw std::invalid_argument("invalid counts");
        std::vector<dag::Device> devices(k);
        for(auto& d:devices) {
            dag::Tick slots;
            if(!(std::cin>>d.memory>>slots)||slots<=0||slots>100000)
                throw std::invalid_argument("invalid device");
            d.slots=static_cast<std::size_t>(slots);
        }
        std::vector<dag::Task> tasks(n);
        for(auto& t:tasks){
            dag::Tick m;
            if(!(std::cin>>t.duration>>t.memory>>t.release>>m)||m<0||m>n)throw std::invalid_argument("invalid task");
            t.predecessors.resize(m);
            for(auto& j:t.predecessors) {
                dag::Tick id;
                if(!(std::cin>>id)||id<0||id>=n)throw std::invalid_argument("invalid predecessor");
                j=static_cast<std::size_t>(id);
            }
        }
        std::string extra;
        if(std::cin>>extra)throw std::invalid_argument("unexpected trailing input");
        auto result=dag::schedule(tasks,devices,p);
        auto error=dag::validate(tasks,devices,result);
        if(!error.empty())throw std::runtime_error(error);
        std::cout<<"task,device,start,end\n";
        for(std::size_t i=0;i<tasks.size();++i){auto x=result.tasks[i];std::cout<<i<<','<<x.device<<','<<x.start<<','<<x.end<<'\n';}
        std::cerr<<"makespan="<<result.makespan<<'\n';
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
