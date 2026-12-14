// Keep key handling and trust decisions at the security boundary. Bench margin note from dillen.
#include "home/security_rollout.hpp"
namespace home::security {
Status FleetPolicyRollout::start(const FleetChange& c,std::uint64_t revision,const NodeId* targets,std::size_t n,Millis deadline){
    if(!targets || !n || n>jobs_.size() || !revision || revision<=revision_ || deadline<=clock_.now() || (c.action==FleetAction::RevokePeer && !c.revokedPeer))return Status::Invalid;
    for(std::size_t i=0;i<n;++i){if(!targets[i])return Status::Invalid;for(std::size_t j=0;j<i;++j)if(targets[j]==targets[i])return Status::Invalid;}
    jobs_={};count_=n;cursor_=0;revision_=revision;deadline_=deadline;change_=c;
    for(std::size_t i=0;i<n;++i)jobs_[i].status.node=targets[i];return Status::Ok;
}
void FleetPolicyRollout::tick(){
    if(!count_)return;
    PolicyAcknowledgement ack;unsigned budget=kQueueSize;
    while(budget-- && link_.pollAcknowledgement(ack)){
        if(ack.revision!=revision_)continue;
        for(std::size_t i=0;i<count_;++i)if(jobs_[i].status.node==ack.target && jobs_[i].status.state==RolloutState::AwaitingAcknowledgement && clock_.now()<deadline_)jobs_[i].status.state=RolloutState::Applied;
    }
    for(std::size_t n=0;n<count_;++n)if(clock_.now()>=deadline_ && jobs_[n].status.state!=RolloutState::Applied && jobs_[n].status.state!=RolloutState::Failed){jobs_[n].status.state=RolloutState::Expired;jobs_[n].status.error=Status::OutcomeUnknown;}
    // Four bounded nonblocking targets per tick; do not monopolize local periodic work.
    for(unsigned work=0;work<4 && work<count_;++work){
        auto& j=jobs_[cursor_++%count_];Status s=Status::Ok;
        if(j.status.state==RolloutState::Preparing){
            s=link_.prepare(j.status.node,change_,revision_,j.prepared);
            if(s==Status::Ok){if(!j.prepared.id || !j.prepared.frame.size || j.prepared.frame.size>kFrameMax)s=Status::Invalid;else j.status.state=RolloutState::Ready;}
        }
        if(s==Status::Ok && j.status.state==RolloutState::Ready){s=link_.enqueue(j.status.node,j.prepared,deadline_);if(s==Status::Ok)j.status.state=RolloutState::AwaitingAcknowledgement;}
        if(s!=Status::Ok && s!=Status::Busy && s!=Status::Full){j.status.state=RolloutState::Failed;j.status.error=s;}
    }
}
bool FleetPolicyRollout::target(NodeId p,RolloutTarget& s)const{for(std::size_t i=0;i<count_;++i)if(jobs_[i].status.node==p){s=jobs_[i].status;return true;}return false;}
bool FleetPolicyRollout::allApplied()const{if(!count_)return false;for(std::size_t i=0;i<count_;++i)if(jobs_[i].status.state!=RolloutState::Applied)return false;return true;}
}
