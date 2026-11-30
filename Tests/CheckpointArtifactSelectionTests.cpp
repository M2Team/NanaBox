// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "CheckpointArtifactSelection.h"
#include <algorithm>
#include <cstdio>
#include <iostream>

using namespace NanaBox;
namespace
{
    int checks=0,failures=0;
    void Check(bool value,char const* name){++checks;if(!value){++failures;std::cerr<<"FAIL: "<<name<<"\n";}}
    template<class F> bool Throws(F&& f){try{f();return false;}catch(std::exception const&){return true;}}
    std::string Id(unsigned n){char b[37];std::snprintf(b,sizeof(b),"00000000-0000-0000-0000-%012u",n);return b;}
    std::string FileId(unsigned n){char b[64];std::snprintf(b,sizeof(b),"1:%032x",n);return b;}
    CheckpointArtifact Item(unsigned n)
    {
        CheckpointArtifact a;a.Id=Id(n);a.BackingIdentity=FileId(n);a.Path="fixture.vhdx";a.OwnerConfiguration=Id(900);
        a.CreationOperation=Id(1000+n);a.RetirementOperation=Id(2000+n);a.Origin=CheckpointArtifactOrigin::AcknowledgedCreation;
        a.Exposure=CheckpointArtifactExposure::ClosedManaged;a.State=CheckpointArtifactState::Retired;a.CreationFlushed=true;a.CreationTime=1;
        return a;
    }
    CheckpointArtifactCensus Complete(){CheckpointArtifactCensus c;c.Complete=true;c.LedgerRevision=7;return c;}
}
int main()
{
    auto parent=Item(1),child=Item(2);auto census=Complete();census.Dependencies[child.BackingIdentity].emplace(parent.BackingIdentity);
    std::vector<CheckpointArtifact> pair{parent,child};
    std::vector<CheckpointArtifactDecision> plans{{parent.Id,"",true,1},{child.Id,"",true,1}};

    auto suggestion=SuggestCheckpointArtifactBatch(pair,plans,census);
    Check(suggestion==std::vector<std::string>({child.Id,parent.Id}),"suggestions order an eligible child before its lexical parent");
    auto both=SelectCheckpointArtifactBatch(pair,plans,census,{parent.Id,child.Id});
    Check(both.Order==std::vector<std::string>({child.Id,parent.Id}),"selected related artifacts are ordered child first");

    auto parentOnly=SelectCheckpointArtifactBatch(pair,plans,census,{parent.Id});
    Check(parentOnly.Order.empty()&&parentOnly.Retained.size()==1&&parentOnly.Retained[0].Id==parent.Id&&
        parentOnly.Retained[0].Reason=="RetainedArtifactDependency","an unselected child retains its selected parent");

    auto childFailed=plans;childFailed[1].Reclaimable=false;childFailed[1].Reason="RecoveryRequired";
    auto failedChild=SelectCheckpointArtifactBatch(pair,childFailed,census,{parent.Id,child.Id});
    Check(failedChild.Order.empty()&&failedChild.Retained.size()==2,
        "a selected but failed/retained child must still protect its selected parent");

    auto pendingChild=plans;pendingChild[1].Reclaimable=false;pendingChild[1].Reason="RecoverProtectedDeletionJournal";
    auto pending=SelectCheckpointArtifactBatch(pair,pendingChild,census,{parent.Id,child.Id});
    Check(pending.Order.empty(),"a pending selected child must protect its ancestors");

    auto ancestor=Item(10),middle=Item(11),descendant=Item(12);auto chainCensus=Complete();
    chainCensus.Dependencies[descendant.BackingIdentity].emplace(middle.BackingIdentity);
    chainCensus.Dependencies[middle.BackingIdentity].emplace(ancestor.BackingIdentity);
    std::vector<CheckpointArtifact> three{ancestor,middle,descendant};
    std::vector<CheckpointArtifactDecision> threePlans{{ancestor.Id,"",true,1},{middle.Id,"",true,1},{descendant.Id,"PendingDelete",false,1}};
    auto retainedDescendant=SelectCheckpointArtifactBatch(three,threePlans,chainCensus,{ancestor.Id,middle.Id,descendant.Id});
    Check(retainedDescendant.Order.empty()&&retainedDescendant.Retained.size()==3,
        "a selected retained descendant protects every selected ancestor");
    auto foreignRoot=SelectCheckpointArtifactBatch(three,{{ancestor.Id,"",true,1},{middle.Id,"",true,1},{descendant.Id,"",true,1}},
        chainCensus,{ancestor.Id,middle.Id});
    Check(foreignRoot.Order.empty()&&foreignRoot.Retained.size()==2,
        "an unselected external root protects a selected intermediate and its ancestor");

    Check(Throws([&]{(void)SelectCheckpointArtifactBatch(pair,plans,census,{Id(1),"{"+Id(1)+"}"});}),
        "duplicate canonical IDs are rejected");
    Check(Throws([&]{std::vector<std::string> tooMany;for(unsigned n=1;n<=65;++n)tooMany.push_back(Id(n));(void)SelectCheckpointArtifactBatch(pair,plans,census,tooMany);}),
        "selection batches over 64 are rejected");
    Check(Throws([&]{(void)SelectCheckpointArtifactBatch(pair,plans,census,{Id(99)});}),
        "selection IDs absent from the inventory are rejected");

    std::vector<CheckpointArtifact> longChain;std::vector<CheckpointArtifactDecision> longChainPlans;auto longChainCensus=Complete();
    for(unsigned n=1;n<=65;++n){longChain.push_back(Item(n));longChainPlans.push_back({Id(n),"",true,1});if(n>1)longChainCensus.Dependencies[FileId(n)].emplace(FileId(n-1));}
    auto firstBatch=SuggestCheckpointArtifactBatch(longChain,longChainPlans,longChainCensus);
    Check(firstBatch.size()==64&&firstBatch.front()==Id(65)&&firstBatch.back()==Id(2),
        "suggestion limit is applied after full-graph child-first ordering");
    auto selectedAll=SelectCheckpointArtifactBatch(longChain,longChainPlans,longChainCensus,firstBatch);
    Check(selectedAll.Order.size()==64&&selectedAll.Retained.empty()&&
        std::find(selectedAll.Order.begin(),selectedAll.Order.end(),Id(1))==selectedAll.Order.end(),
        "the 64-item suggestion limit leaves the oldest ancestor for a later batch");

    std::cout<<"Checkpoint artifact selection tests: "<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
