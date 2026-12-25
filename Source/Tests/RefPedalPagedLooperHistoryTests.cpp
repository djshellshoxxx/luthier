// Recovered unchanged from b1b86117ce089df4ece26d3472e77430ee6093df.
// Keep this generic history regression independent of model-specific state work.
#include "TestFramework.h"
#include "../ReferencePedals/Common/PagedLooperCore.h"
#include "../ReferencePedals/Services/AssetStore.h"
#include <chrono>
#include <thread>
#include <vector>

using namespace luthier::reference;
using namespace luthier::reference::common;

namespace
{
struct PagedFixture
{
    juce::File path=juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("paged-core-"+juce::Uuid().toString());
    AssetStore store{path};
    ~PagedFixture(){path.deleteRecursively();}
};

PagedLooperCore::Config tiny()
{
    PagedLooperCore::Config c;c.sampleRate=1000;c.seconds=.064;c.pageFrames=16;c.writePages=16;c.readPages=8;c.readAhead=3;c.ramBudget=8*1024*1024;c.storageBudget=1024*1024;return c;
}

bool ready(PagedLooperCore& core,PagedLooperCore::Graph* out=nullptr)
{
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    do
    {
        core.process(nullptr,nullptr,0);PagedLooperCore::Graph graph;
        if(core.capture(graph) && graph.status==PagedLooperCore::CaptureStatus::Ready && core.playbackReady() && graph.retiredCount==0){if(out)*out=graph;return true;}
        std::this_thread::yield();
    }while(std::chrono::steady_clock::now()<until);
    return false;
}

void process(PagedLooperCore& core,int n,double inL,double inR,std::vector<double>* lOut=nullptr)
{
    std::vector<double> l(size_t(n),inL),r(size_t(n),inR);core.process(l.data(),r.data(),n);if(lOut)*lOut=std::move(l);
}
}

LUTHIER_TEST(RefPedalPagedLooper, seededRandomUndoRedoPreservesExactAcceptedLayerAudio)
{
    PagedFixture f;auto config=tiny();config.undoDepth=8;PagedLooperCore core;CHECK(core.prepare(f.store,config));
    core.apply(LooperAction::Record);process(core,32,.125,-.125);core.apply(LooperAction::Play);CHECK(ready(core));
    for(int i=0;i<6;++i){core.apply(LooperAction::Overdub);process(core,32,double(i+1)/128.,-double(i+1)/128.);core.apply(LooperAction::Play);CHECK(ready(core));}
    int active=6;juce::Random random(0x5eeda11);std::vector<double> audio;
    for(int action=0;action<100;++action)
    {
        const bool undo=random.nextBool();core.apply(undo?LooperAction::Undo:LooperAction::Redo);
        if(undo && active>0)--active;else if(!undo && active<6)++active;
        const double expected=.125+double(active*(active+1))/256.;
        process(core,32,0,0,&audio);for(double sample:audio)CHECK_NEAR(sample,expected,0);
        PagedLooperCore::Graph graph;CHECK(core.capture(graph));CHECK(graph.layerCount==active);CHECK(graph.redoCount==6-active);CHECK(core.faults()==0);
    }
}
