// OWNER: WP16
// Suite names start with RefPedal so 'LuthierTests refpedal' selects them (plan sec 1, E24).
#include "TestFramework.h"
#include "../ReferencePedals/Common/Rc5PressCycle.h"
#include "../ReferencePedals/Common/PagedLooperCore.h"
#include "../ReferencePedals/Services/AssetStore.h"
#include <chrono>
#include <thread>

using namespace luthier::reference;
using namespace luthier::reference::common;
namespace luthier::tests { long allocationsOnThisThread() noexcept; }

LUTHIER_TEST(RefPedalBossRc5, immediateMainPressCycleUsesActualRamAndPagedCores)
{
    const auto directory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("rc5-press-"+juce::Uuid().toString());
    {
        AssetStore store(directory);
        for(double rate:{44100.,48000.,88200.,96000.,192000.})for(int block:{1,16,512})
        {
            LooperCore ram;PagedLooperCore paged;
            CHECK(ram.prepare(rate,.01,2,2000000));ram.setSeamMilliseconds(0);
            PagedLooperCore::Config config;config.sampleRate=rate;config.seconds=.01;
            config.pageFrames=16;config.writePages=16;config.readPages=8;config.readAhead=3;
            config.undoDepth=2;config.ramBudget=8*1024*1024;config.storageBudget=1024*1024;
            CHECK(paged.prepare(store,config));paged.setSeamMilliseconds(0);
            auto exercise=[&](auto& core,auto wait)
            {
                using State=LooperCore::State;
                Rc5PressCycle pedal;
                const auto down=[&]{if(auto action=pedal.down(core.state()))core.apply(*action);};
                std::array<double,512> left{},right{};
                auto render=[&](int frames,double input)
                {
                    while(frames>0)
                    {
                        const int n=std::min(frames,block);left.fill(input);right.fill(-input);
                        core.process(left.data(),right.data(),n);frames-=n;
                    }
                };
                const auto edge=[&](State expected)
                {
                    const auto clock=core.samplePosition();
                    const auto allocations=luthier::tests::allocationsOnThisThread();
                    down();down(); // held duplicate cannot advance twice
                    const bool correct=core.state()==expected;
                    pedal.up();pedal.up();
                    const bool releaseUnchanged=core.state()==expected;
                    CHECK(luthier::tests::allocationsOnThisThread()==allocations);
                    CHECK(correct);CHECK(releaseUnchanged);CHECK(core.samplePosition()==clock);
                };
                // A press may close a zero-frame recording; use the core's
                // resulting Empty state rather than an imagined cycle index.
                pedal.up();pedal.up();
                const auto emptyAllocations=luthier::tests::allocationsOnThisThread();
                down();pedal.up();down();down();
                const bool closedEmpty=core.state()==State::Empty && core.length()==0;
                pedal.reset();
                CHECK(luthier::tests::allocationsOnThisThread()==emptyAllocations);
                CHECK(closedEmpty);CHECK(core.state()==State::Empty);CHECK(core.samplePosition()==0);
                edge(State::Recording);render(32,.125);edge(State::Playing);
                CHECK(core.length()==32);CHECK(wait());
                render(int(std::ceil(rate*.01/32))*32,0);
                edge(State::Overdubbing);render(32,.0625);edge(State::Playing);
                CHECK(wait());CHECK(core.undoDepth()==1);CHECK(core.canUndo());
                left.fill(0);right.fill(0);core.process(left.data(),right.data(),32,1,0);
                bool exact=true;
                for(int i=0;i<32;++i)exact &= left[i]==.1875 && right[i]==-.1875;
                CHECK(exact);
                core.apply(LooperAction::Stop);edge(State::Playing); // no release/window delay
                edge(State::Overdubbing);
                const auto clock=core.samplePosition();const auto depth=core.undoDepth();
                down(); // physical down remains held across an external transport action
                core.apply(LooperAction::Stop);down();CHECK(core.state()==State::Stopped);
                const auto beforeReset=core.state();pedal.reset();
                CHECK(core.state()==beforeReset);CHECK(core.samplePosition()==clock);
                CHECK(core.undoDepth()==depth+1);
                down();CHECK(core.state()==State::Playing);pedal.up();
                core.apply(LooperAction::Clear);edge(State::Recording);
                CHECK(core.length()==0);CHECK(core.undoDepth()==0);
                core.apply(LooperAction::Clear);
            };
            exercise(ram,[]{return true;});
            exercise(paged,[&]
            {
                const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
                do
                {
                    paged.process(nullptr,nullptr,0);PagedLooperCore::Graph graph;
                    if(paged.capture(graph) && graph.status==PagedLooperCore::CaptureStatus::Ready
                        && paged.playbackReady() && graph.retiredCount==0)return true;
                    std::this_thread::yield();
                }while(std::chrono::steady_clock::now()<until);
                return false;
            });
        }
    }
    CHECK(directory.deleteRecursively());
}

LUTHIER_TEST(RefPedalBossRc5, immediatePressOnUnpreparedCoresRemainsSafe)
{
    LooperCore ram;PagedLooperCore paged;Rc5PressCycle pedal;
    const auto allocations=luthier::tests::allocationsOnThisThread();
    for(int i=0;i<2;++i)if(auto action=pedal.down(ram.state()))ram.apply(*action);
    pedal.up();pedal.reset();
    for(int i=0;i<2;++i)if(auto action=pedal.down(paged.state()))paged.apply(*action);
    pedal.up();pedal.reset();
    CHECK(luthier::tests::allocationsOnThisThread()==allocations);
    CHECK(ram.state()==LooperCore::State::Empty);CHECK(paged.state()==LooperCore::State::Empty);
}

// ---------------------------------------------------------------------------
// BossRc5 model wrapper (Models/boss_rc5.*), spec sec 2.2, 4.3, 8 and 9.
#include "../ReferencePedals/Models/boss_rc5.h"
#include "../ReferencePedals/Board.h"
#include "../ReferencePedals/BoardModel.h"
#include "../ReferencePedals/BoardState.h"
#include "../ReferencePedals/PedalRegistry.h"
#include <memory>
#include <vector>
namespace
{
using luthier::reference::models::BossRc5;
struct Rc5Fixture
{
    juce::File directory=juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("rc5-wrapper-"+juce::Uuid().toString());
    std::unique_ptr<AssetStore> store=std::make_unique<AssetStore>(directory);
    ~Rc5Fixture(){store.reset();directory.deleteRecursively();}
    std::unique_ptr<BossRc5> make(double rate,bool withStore=true,int block=512)
    {
        auto pedal=std::make_unique<BossRc5>();PedalServices services;services.assets=withStore?store.get():nullptr;
        services.instanceSeed=7;services.maxBlock=block;services.sampleRate=rate;pedal->setServices(services);pedal->prepare(rate,block,1);return pedal;
    }
};
float norm(int index,double value){return float(BossRc5::descriptor().params[index].toNormalised(value));}
// Drives completed worker I/O without rendering audio.
bool waitReady(BossRc5& pedal)
{
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    do
    {
        pedal.process(nullptr,nullptr,0);PagedLooperCore::Graph graph;
        if(pedal.captureLoop(graph) && graph.status==PagedLooperCore::CaptureStatus::Ready && pedal.playbackReady())return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }while(std::chrono::steady_clock::now()<until);
    return false;
}
// Renders n frames of a generator in blocks; returns the left output.
template<class F> std::vector<double> render(BossRc5& pedal,int n,F input,int block=64,std::vector<double>* rightOut=nullptr)
{
    std::vector<double> l(static_cast<size_t>(n)),r(static_cast<size_t>(n));
    for(int i=0;i<n;++i){const auto x=input(i);l[size_t(i)]=x.first;r[size_t(i)]=x.second;}
    for(int i=0;i<n;i+=block)pedal.process(l.data()+i,r.data()+i,std::min(block,n-i));
    if(rightOut)*rightOut=r;
    return l;
}
auto silence=[](int){return std::pair<double,double>{0,0};};
void tap(BossRc5& pedal){pedal.onFoot({true});pedal.onFoot({false});}
// Records `frames` of the generator then closes the loop into PLAY.
template<class F> void recordLoop(BossRc5& pedal,int frames,F input)
{
    tap(pedal);render(pedal,frames,input);tap(pedal);
}
}

LUTHIER_TEST(RefPedalBossRc5, wrapperDescriptorMatchesReconciledParameterTableAndLanes)
{
    const auto& d=BossRc5::descriptor();
    CHECK(juce::String(d.modelId)=="boss-rc5");CHECK(juce::String(d.paramPrefix)=="boss_rc5_");CHECK(d.numParams==24);
    const char* lanes[]{"loop_level","rhythm_level","rhythm_on","tempo","pattern","variation","kit","memory","reverse","hold_ms","dtap_ms","dry_mute","half_speed"};
    int lane=0;
    for(int i=0;i<d.numParams;++i)
    {
        const auto& p=d.params[i];CHECK(juce::String(p.id).startsWith(d.paramPrefix));
        if(!p.isLaneExcluded()){CHECK(lane<13);if(lane<13)CHECK(juce::String(p.id)=="boss_rc5_"+juce::String(lanes[lane]));++lane;}
    }
    CHECK(lane==13);
    for(int i:{BossRc5::Pedal1,BossRc5::Pedal2,BossRc5::Pedal3})CHECK(d.params[i].kind==ParamKind::Momentary);
    for(int i:{BossRc5::Lofi,BossRc5::RamCapMb})CHECK(d.params[i].has(PF_Config));
    for(int i:{BossRc5::SyncClock,BossRc5::Quantize,BossRc5::ExpTarget,BossRc5::Exp,BossRc5::ClockOut})CHECK(d.params[i].has(PF_Ext));
    CHECK_NEAR(d.params[BossRc5::LoopLevel].def,100,0);CHECK_NEAR(d.params[BossRc5::Tempo].min,40,0);CHECK_NEAR(d.params[BossRc5::Tempo].max,300,0);
    CHECK_NEAR(d.params[BossRc5::HoldMs].def,2000,0);CHECK_NEAR(d.params[BossRc5::DtapMs].def,400,0);
    CHECK(BossRc5::prepareMemory(48000,512,1,nullptr).ownedBytes==sizeof(BossRc5));
    CHECK(BossRc5::prepareMemory(0,512,1,nullptr).ownedBytes==kUnknownPreparedMemoryBytes);
}

LUTHIER_TEST(RefPedalBossRc5, wrapperRecordsExactLengthAndPlaysBackRecordedAudio)
{
    for(double rate:{44100.,48000.,96000.})
    {
        Rc5Fixture f;auto pedal=f.make(rate);CHECK(pedal->looperAvailable());CHECK(pedal->transportState()==BossRc5::State::Empty);
        const int frames=int(rate*.1);
        auto signal=[](int i){return std::pair<double,double>{.3*std::sin(i*.01),-.2*std::cos(i*.013)};};
        tap(*pedal);CHECK(pedal->transportState()==BossRc5::State::Recording);
        const auto dry=render(*pedal,frames,signal);
        for(int i=0;i<frames;++i)CHECK_NEAR(dry[size_t(i)],signal(i).first,0); // dry unchanged while recording
        tap(*pedal);CHECK(pedal->transportState()==BossRc5::State::Playing);CHECK(pedal->loopLength()==uint64_t(frames));
        CHECK(waitReady(*pedal));
        std::vector<double> right;const auto out=render(*pedal,frames,silence,64,&right);
        const int edge=int(rate*.006); // 5 ms playback fade + 2 ms seam
        double error=0;for(int i=edge;i<frames-edge;++i)error=std::max({error,std::abs(out[size_t(i)]-double(float(signal(i).first))),std::abs(right[size_t(i)]-double(float(signal(i).second)))});
        CHECK_NEAR(error,0,1e-12);
    }
}

LUTHIER_TEST(RefPedalBossRc5, wrapperLoopLevelIsLinearToTwoAndDryIsUnchanged)
{
    Rc5Fixture f;auto pedal=f.make(48000);
    recordLoop(*pedal,4800,[](int){return std::pair<double,double>{.25,-.25};});CHECK(waitReady(*pedal));
    for(double level:{0.,50.,100.,150.,200.})
    {
        pedal->setParam(BossRc5::LoopLevel,norm(BossRc5::LoopLevel,level));
        render(*pedal,4800,silence); // past the 20 ms smoothing
        const auto out=render(*pedal,4800,silence);
        const double expected=.25*level/100;
        if(level==0)CHECK_NEAR(out[2400],0,1e-12);
        else CHECK_NEAR(20*std::log10(out[2400]/expected),0,.1);
    }
    pedal->setParam(BossRc5::Pedal2,1);pedal->setParam(BossRc5::Pedal2,0); // CTL1 stops
    CHECK(pedal->transportState()==BossRc5::State::Stopped);render(*pedal,4800,silence);
    const auto dry=render(*pedal,480,[](int i){return std::pair<double,double>{.1*std::sin(i*.1),.2};});
    for(int i=0;i<480;++i)CHECK_NEAR(dry[size_t(i)],.1*std::sin(i*.1),0);
}

LUTHIER_TEST(RefPedalBossRc5, wrapperDoublePressStopsAndSlowSecondPressClosesOverdub)
{
    Rc5Fixture f;auto pedal=f.make(48000);
    recordLoop(*pedal,9600,[](int){return std::pair<double,double>{.25,.25};});CHECK(waitReady(*pedal));
    tap(*pedal);CHECK(pedal->transportState()==BossRc5::State::Overdubbing); // provisional
    render(*pedal,int(48000*.3),silence);tap(*pedal);              // 300 ms < 400 ms window
    CHECK(pedal->transportState()==BossRc5::State::Stopped);
    const auto stopped=render(*pedal,4800,silence);CHECK_NEAR(stopped.back(),0,0);
    tap(*pedal);CHECK(pedal->transportState()==BossRc5::State::Playing);CHECK(waitReady(*pedal));
    tap(*pedal);render(*pedal,int(48000*.5),silence);tap(*pedal);  // 500 ms: ordinary second press
    CHECK(pedal->transportState()==BossRc5::State::Playing);
}

LUTHIER_TEST(RefPedalBossRc5, wrapperHoldUndoesRedoesAndClearsOnlyFromStop)
{
    Rc5Fixture f;auto pedal=f.make(48000);const int loop=24000,hold=48000*2; // 0.5 s loop, 2 s hold
    recordLoop(*pedal,loop,[](int){return std::pair<double,double>{.25,.25};});CHECK(waitReady(*pedal));
    tap(*pedal);render(*pedal,loop-480,[](int){return std::pair<double,double>{.125,.125};});tap(*pedal); // one overdub pass
    CHECK(pedal->transportState()==BossRc5::State::Playing);CHECK(waitReady(*pedal));
    auto level=[&]{CHECK(waitReady(*pedal));render(*pedal,loop,silence);return render(*pedal,loop,silence)[size_t(loop/2)];};
    CHECK_NEAR(level(),.375,1e-12);
    pedal->onFoot({true});render(*pedal,hold+64,[](int){return std::pair<double,double>{.5,.5};});pedal->onFoot({false}); // hold: undo
    CHECK(pedal->transportState()==BossRc5::State::Playing);CHECK_NEAR(level(),.25,1e-12);
    pedal->onFoot({true});render(*pedal,hold+64,[](int){return std::pair<double,double>{.5,.5};});pedal->onFoot({false}); // hold again: redo
    CHECK_NEAR(level(),.375,1e-12);
    pedal->setParam(BossRc5::Pedal3,1);pedal->setParam(BossRc5::Pedal3,0);CHECK_NEAR(level(),.25,1e-12); // CTL2: undo
    CHECK((pedal->readUiMeters().faults&(LooperStorage::writeOverrun|LooperStorage::readUnderrun|LooperStorage::ioFailure))==0);
    pedal->setParam(BossRc5::Pedal2,1);pedal->setParam(BossRc5::Pedal2,0);CHECK(pedal->transportState()==BossRc5::State::Stopped);
    render(*pedal,int(48000*.5),silence);
    pedal->onFoot({true});render(*pedal,hold-1,silence,1);pedal->onFoot({false});    // one sample short: no clear
    CHECK(pedal->transportState()==BossRc5::State::Playing);CHECK(pedal->loopLength()==uint64_t(loop));
    pedal->setParam(BossRc5::Pedal2,1);pedal->setParam(BossRc5::Pedal2,0);render(*pedal,int(48000*.5),silence);
    pedal->onFoot({true});render(*pedal,hold,silence,1);pedal->onFoot({false});
    CHECK(pedal->transportState()==BossRc5::State::Empty);CHECK(pedal->loopLength()==0);
}

LUTHIER_TEST(RefPedalBossRc5, wrapperOverdubContinuesAcrossPassesAndUndoRemovesTheLastPass)
{
    Rc5Fixture f;auto pedal=f.make(48000);const int loop=12000;
    recordLoop(*pedal,loop,[](int){return std::pair<double,double>{.25,.25};});CHECK(waitReady(*pedal));
    // The worker folds each retired pass while the next plays; render at real-time pace.
    auto realtime=[&](int frames,double value){for(int i=0;i<frames;i+=512){const int n=std::min(512,frames-i);
        render(*pedal,n,[value](int){return std::pair<double,double>{value,value};},512);std::this_thread::sleep_for(std::chrono::microseconds(int(1e6*n/48000)));}};
    tap(*pedal);realtime(3*loop,.125);
    CHECK(pedal->transportState()==BossRc5::State::Overdubbing); // still overdubbing after three wraps
    realtime(loop/2,.0625);tap(*pedal);
    CHECK((pedal->readUiMeters().faults&(LooperStorage::writeOverrun|LooperStorage::readUnderrun))==0);
    CHECK(waitReady(*pedal));render(*pedal,loop,silence);const auto both=render(*pedal,loop,silence);
    // Playback resumes at loop/2 (where the closing press landed): output i is loop frame (i+loop/2)%loop.
    CHECK_NEAR(both[size_t(3*loop/4)],.25+3*.125+.0625,1e-12);CHECK_NEAR(both[size_t(loop/4)],.25+3*.125,1e-12);
    pedal->setParam(BossRc5::Pedal3,1);pedal->setParam(BossRc5::Pedal3,0);CHECK(waitReady(*pedal));
    render(*pedal,loop,silence);const auto undone=render(*pedal,loop,silence);
    CHECK_NEAR(undone[size_t(loop/4)],.25+3*.125,1e-12);CHECK_NEAR(undone[size_t(3*loop/4)],.25+3*.125,1e-12);
}

LUTHIER_TEST(RefPedalBossRc5, wrapperWithoutAssetStorePassesDryRunsRhythmAndReportsFault)
{
    Rc5Fixture f;auto pedal=f.make(48000,false);CHECK(!pedal->looperAvailable());
    tap(*pedal);CHECK(pedal->transportState()==BossRc5::State::Empty);
    const auto out=render(*pedal,4800,[](int i){return std::pair<double,double>{.1*std::sin(i*.05),0};});
    for(int i=0;i<4800;++i)CHECK_NEAR(out[size_t(i)],.1*std::sin(i*.05),0);
    CHECK(pedal->readUiMeters().faults==BossRc5::noAssetStore);
    pedal->setParam(BossRc5::RhythmOn,1);const auto beat=render(*pedal,48000,silence);
    double energy=0;for(double x:beat)energy+=x*x;CHECK(energy>1e-3);
}

LUTHIER_TEST(RefPedalBossRc5, wrapperTempoFollowsHostOnlyInAutoSync)
{
    Rc5Fixture f;auto pedal=f.make(48000,false);
    TimeInfo host;host.valid=host.playing=true;host.bpm=90;pedal->setTime(host);render(*pedal,64,silence);CHECK_NEAR(pedal->rhythmTempo(),90,0);
    pedal->setParam(BossRc5::SyncClock,1);render(*pedal,64,silence);CHECK_NEAR(pedal->rhythmTempo(),120,1e-4);
    pedal->setParam(BossRc5::Tempo,norm(BossRc5::Tempo,300));host.bpm=500;pedal->setTime(host);render(*pedal,64,silence);CHECK_NEAR(pedal->rhythmTempo(),300,1e-3);
    pedal->setParam(BossRc5::SyncClock,0);render(*pedal,64,silence);CHECK_NEAR(pedal->rhythmTempo(),300,0); // clamped host tempo
}

LUTHIER_TEST(RefPedalBossRc5, tempoButtonEightTapsSetInternalTempoAtFiveRates)
{
    const auto& desc=BossRc5::descriptor();
    int tapIndex=-1;
    for(int i=0;i<desc.numParams;++i)
        if(juce::String(desc.params[i].id)=="boss_rc5_tap")tapIndex=i;
    CHECK(tapIndex>=0);
    if(tapIndex<0)return;
    CHECK(desc.params[tapIndex].kind==ParamKind::Trigger);
    CHECK(desc.params[tapIndex].isLaneExcluded());
    for(double rate:{44100.,48000.,88200.,96000.,192000.})
    {
        Rc5Fixture f;auto pedal=f.make(rate,false,512);
        pedal->setParam(BossRc5::SyncClock,1);
        pedal->setParam(BossRc5::Tempo,norm(BossRc5::Tempo,90));
        render(*pedal,int(rate*.2),silence,512);
        for(int i=0;i<8;++i)
        {
            pedal->setParam(tapIndex,1);pedal->setParam(tapIndex,0);
            if(i!=7)render(*pedal,int(rate*.5),silence,512);
        }
        render(*pedal,1,silence,1);
        CHECK_NEAR(pedal->rhythmTempo(),120.,.5);
    }
}

LUTHIER_TEST(RefPedalBossRc5, tempoTapKeepsHostClockAuthorityAndManualTempoCanReplaceIt)
{
    Rc5Fixture f;auto pedal=f.make(48000,false,512);
    TimeInfo host;host.valid=host.playing=true;host.bpm=75;pedal->setTime(host);
    const auto allocations=luthier::tests::allocationsOnThisThread();
    pedal->setParam(BossRc5::TapTempo,1);pedal->setParam(BossRc5::TapTempo,0);
    CHECK(luthier::tests::allocationsOnThisThread()==allocations);
    render(*pedal,24000,silence,512);
    pedal->setParam(BossRc5::TapTempo,1);pedal->setParam(BossRc5::TapTempo,1);
    pedal->setParam(BossRc5::TapTempo,0);
    render(*pedal,1,silence,1);CHECK_NEAR(pedal->rhythmTempo(),75,1e-9);
    host.playing=false;pedal->setTime(host);render(*pedal,1,silence,1);
    CHECK_NEAR(pedal->rhythmTempo(),120,.5);
    pedal->setParam(BossRc5::Tempo,norm(BossRc5::Tempo,90));
    render(*pedal,9600,silence,512);CHECK_NEAR(pedal->rhythmTempo(),90,.5);
}

LUTHIER_TEST(RefPedalBossRc5, tappedInternalTempoSurvivesExtraStateWithoutLoopAsset)
{
    Rc5Fixture f;auto source=f.make(48000,false,512);
    source->setParam(BossRc5::SyncClock,1);
    source->setParam(BossRc5::Tempo,norm(BossRc5::Tempo,90));
    source->setParam(BossRc5::TapTempo,1);source->setParam(BossRc5::TapTempo,0);
    render(*source,24000,silence,512);
    source->setParam(BossRc5::TapTempo,1);source->setParam(BossRc5::TapTempo,0);
    render(*source,1,silence,1);CHECK_NEAR(source->rhythmTempo(),120,.5);
    juce::var extra;source->saveExtra(extra);
    const auto json=juce::JSON::toString(extra);
    juce::var decoded;CHECK(juce::JSON::parse(json,decoded).wasOk());
    auto restored=f.make(48000,false,512);
    restored->setParam(BossRc5::SyncClock,1);
    restored->setParam(BossRc5::Tempo,norm(BossRc5::Tempo,90));
    restored->loadExtra(decoded);
    render(*restored,1,silence,1);CHECK_NEAR(restored->rhythmTempo(),120,.5);
}

LUTHIER_TEST(RefPedalBossRc5, tappedTempoExtraStateValidatesAndSurvivesPrepare)
{
    Rc5Fixture f;auto pedal=std::make_unique<BossRc5>();
    pedal->setParam(BossRc5::Tempo,norm(BossRc5::Tempo,90));
    juce::var valid(new juce::DynamicObject());
    valid.getDynamicObject()->setProperty("rc5TapTempoBpm",120.0);
    pedal->loadExtra(valid);pedal->prepare(48000,512,1);
    pedal->setParam(BossRc5::SyncClock,1);render(*pedal,1,silence,1);
    CHECK_NEAR(pedal->rhythmTempo(),120,.5);
    juce::var saved;pedal->saveExtra(saved);
    CHECK_NEAR(double(saved["rc5TapTempoBpm"]),120,1e-9);
    juce::var bad(new juce::DynamicObject());
    bad.getDynamicObject()->setProperty("rc5TapTempoBpm",1000.0);
    pedal->loadExtra(bad);render(*pedal,1,silence,1);CHECK_NEAR(pedal->rhythmTempo(),120,.5);
    juce::var legacy(new juce::DynamicObject());pedal->loadExtra(legacy);
    render(*pedal,1,silence,1);CHECK_NEAR(pedal->rhythmTempo(),90,.5);
    pedal->saveExtra(saved);CHECK(!saved.hasProperty("rc5TapTempoBpm"));
}

LUTHIER_TEST(RefPedalBossRc5, boardRestoreKeepsTappedTempoThroughInitialParameterSnapshot)
{
    PedalRegistry::TestScope scope;
    const auto factory=+[]()->std::unique_ptr<IPedal>{return std::make_unique<BossRc5>();};
    CHECK(PedalRegistry::add(BossRc5::descriptor(),factory,&BossRc5::prepareMemory));
    Board board;CHECK(board.setAssetStore(nullptr));board.prepare(48000,512);
    PedalInstance instance;instance.modelId=BossRc5::descriptor().modelId;instance.slot=0;
    for(int i=0;i<BossRc5::descriptor().numParams;++i)
        instance.params[size_t(i)]=float(BossRc5::descriptor().params[i].defaultNormalised());
    instance.params[BossRc5::Tempo]=norm(BossRc5::Tempo,90);
    instance.params[BossRc5::SyncClock]=1;
    instance.extras=juce::var(new juce::DynamicObject());
    instance.extras.getDynamicObject()->setProperty("rc5TapTempoBpm",120.0);
    BoardSettings settings;settings.enabled=true;
    juce::String error;CHECK_MSG(board.model().replaceAll({instance},settings,&error),error);
    double left[512]{},right[512]{};juce::MidiBuffer in,out;
    board.beginBlock(in,{},512);board.processStereo(left,right,512,Placement::beforeExistingPre);board.endBlock(out);
    const auto meter=board.readPedalMeters(0);
    CHECK(meter.present);CHECK((meter.model.available&UiTempo)!=0);
    CHECK_NEAR(meter.model.bpm,120,.5);
}

LUTHIER_TEST(RefPedalBossRc5, boardExplicitSameTempoWriteBeforeFirstBlockOverridesRestoredTap)
{
    PedalRegistry::TestScope scope;
    const auto factory=+[]()->std::unique_ptr<IPedal>{return std::make_unique<BossRc5>();};
    CHECK(PedalRegistry::add(BossRc5::descriptor(),factory,&BossRc5::prepareMemory));
    Board board;CHECK(board.setAssetStore(nullptr));board.prepare(48000,512);
    PedalInstance instance;instance.modelId=BossRc5::descriptor().modelId;instance.slot=0;
    for(int i=0;i<BossRc5::descriptor().numParams;++i)
        instance.params[size_t(i)]=float(BossRc5::descriptor().params[i].defaultNormalised());
    instance.params[BossRc5::Tempo]=norm(BossRc5::Tempo,90);instance.params[BossRc5::SyncClock]=1;
    instance.extras=juce::var(new juce::DynamicObject());
    instance.extras.getDynamicObject()->setProperty("rc5TapTempoBpm",120.0);
    BoardSettings settings;settings.enabled=true;
    juce::String error;CHECK_MSG(board.model().replaceAll({instance},settings,&error),error);
    CHECK(board.model().apply(cmd::SetParam{instance.instanceId,BossRc5::Tempo,norm(BossRc5::Tempo,90)}));
    double left[512]{},right[512]{};juce::MidiBuffer in,out;
    board.beginBlock(in,{},512);board.processStereo(left,right,512,Placement::beforeExistingPre);board.endBlock(out);
    const auto meter=board.readPedalMeters(0);CHECK(meter.present);CHECK_NEAR(meter.model.bpm,90,.5);
}

LUTHIER_TEST(RefPedalBossRc5, boardHostTempoWriteBeforeFirstBlockOverridesRestoredTap)
{
    PedalRegistry::TestScope scope;
    const auto factory=+[]()->std::unique_ptr<IPedal>{return std::make_unique<BossRc5>();};
    CHECK(PedalRegistry::add(BossRc5::descriptor(),factory,&BossRc5::prepareMemory));
    Board board;CHECK(board.setAssetStore(nullptr));board.prepare(48000,512);
    PedalInstance instance;instance.modelId=BossRc5::descriptor().modelId;instance.slot=0;
    for(int i=0;i<BossRc5::descriptor().numParams;++i)
        instance.params[size_t(i)]=float(BossRc5::descriptor().params[i].defaultNormalised());
    instance.params[BossRc5::Tempo]=norm(BossRc5::Tempo,90);instance.params[BossRc5::SyncClock]=1;
    instance.extras=juce::var(new juce::DynamicObject());
    instance.extras.getDynamicObject()->setProperty("rc5TapTempoBpm",120.0);
    BoardSettings settings;settings.enabled=true;
    juce::String error;CHECK_MSG(board.model().replaceAll({instance},settings,&error),error);
    const auto lanes=PedalRegistry::buildLaneMap(BossRc5::descriptor());
    int tempoLane=-1;for(int i=0;i<lanes.numLanes;++i)if(lanes.laneToParam[i]==BossRc5::Tempo)tempoLane=i;
    CHECK(tempoLane>=0);if(tempoLane<0)return;
    HostAutomationSnapshot host;const int field=3+1+tempoLane;
    host.values[size_t(field)]=norm(BossRc5::Tempo,90);host.serials[size_t(field)]=1;
    board.setHostAutomation(host);
    double left[512]{},right[512]{};juce::MidiBuffer in,out;
    board.beginBlock(in,{},512);board.processStereo(left,right,512,Placement::beforeExistingPre);board.endBlock(out);
    const auto meter=board.readPedalMeters(0);CHECK(meter.present);CHECK_NEAR(meter.model.bpm,90,.5);
}

LUTHIER_TEST (RefPedalBossRc5, savedBoardKeepsTheTempoThatSupersededARestoredTap)
{
    PedalRegistry::TestScope registry;
    CHECK (PedalRegistry::add (BossRc5::descriptor(), +[] () -> std::unique_ptr<IPedal>
        { return std::make_unique<BossRc5>(); }, &BossRc5::prepareMemory));

    const auto& desc = BossRc5::descriptor();
    const int lane = PedalRegistry::buildLaneMap (desc).paramToLane[BossRc5::Tempo];
    CHECK (lane >= 0);
    if (lane < 0) return;
    const auto renderTempo = [] (Board& board)
    {
        std::array<double, 128> left {}, right {};
        juce::MidiBuffer in, out;
        for (int i = 0; i < 32; ++i)
        {
            board.beginBlock (in, {}, 128);
            board.processStereo (left.data(), right.data(), 128, Placement::beforeExistingPre);
            board.endBlock (out);
        }
        return board.readPedalMeters (0).model.bpm;
    };

    for (const bool fromHost : { false, true })
    {
        PedalInstance instance;
        instance.modelId = desc.modelId;
        instance.slot = 0;
        for (int i = 0; i < desc.numParams; ++i)
            instance.params[static_cast<size_t> (i)] = static_cast<float> (desc.params[i].defaultNormalised());
        instance.params[BossRc5::SyncClock] = 1;
        instance.params[BossRc5::Tempo] = norm (BossRc5::Tempo, 90);
        instance.extras = new juce::DynamicObject();
        instance.extras.getDynamicObject()->setProperty ("rc5TapTempoBpm", 130.0);
        instance.extras.getDynamicObject()->setProperty ("vendorExtension", "keep this field");

        Board board;
        CHECK (board.setAssetStore (nullptr));
        board.prepare (48000, 128);
        BoardSettings settings;
        settings.enabled = true;
        juce::String error;
        CHECK_MSG (board.model().replaceAll ({ instance }, settings, &error), error);
        CHECK_NEAR (renderTempo (board), 130., 0.01);

        const float value = norm (BossRc5::Tempo, 82);
        const cmd::SetParam edit { instance.instanceId, BossRc5::Tempo, value };
        if (fromHost)
        {
            HostAutomationSnapshot host;
            host.values[static_cast<size_t> (4 + lane)] = value;
            host.serials[static_cast<size_t> (4 + lane)] = 1;
            board.setHostAutomation (host);
            CHECK (board.model().applyHostEcho (edit));
        }
        else
            CHECK (board.model().apply (edit));
        CHECK_NEAR (renderTempo (board), 82., 0.01);

        std::vector<PedalInstance> saved;
        board.model().snapshot (saved, settings);
        juce::var encoded;
        CHECK_MSG (BoardState::encode (saved, settings, encoded, &error), error);
        saved.clear();
        CHECK_MSG (BoardState::decode (juce::JSON::parse (juce::JSON::toString (encoded)), saved, settings, &error), error);
        CHECK (saved.size() == 1);
        if (saved.size() != 1) continue;
        CHECK (! saved.front().extras.hasProperty ("rc5TapTempoBpm"));
        CHECK (saved.front().extras["vendorExtension"].toString() == "keep this field");
        Board recalled;
        CHECK (recalled.setAssetStore (nullptr));
        recalled.prepare (48000, 128);
        CHECK_MSG (recalled.model().replaceAll (saved, settings, &error), error);
        CHECK_NEAR (renderTempo (recalled), 82., 0.01);
    }
}

LUTHIER_TEST(RefPedalBossRc5, wrapperStateRoundTripRestoresTheLoopInEitherLoadOrder)
{
    Rc5Fixture f;juce::var extra;const int frames=4800;
    auto signal=[](int i){return std::pair<double,double>{.3*std::sin(i*.02),.1};};
    {
        auto pedal=f.make(48000);recordLoop(*pedal,frames,signal);CHECK(waitReady(*pedal));pedal->saveExtra(extra);
        CHECK(extra.hasProperty("looper"));
    }
    for(bool loadFirst:{true,false})
    {
        auto pedal=std::make_unique<BossRc5>();PedalServices s;s.assets=f.store.get();s.sampleRate=48000;s.maxBlock=512;pedal->setServices(s);
        if(loadFirst)pedal->loadExtra(extra);
        pedal->prepare(48000,512,1);
        if(!loadFirst)pedal->loadExtra(extra);
        CHECK(pedal->transportState()==BossRc5::State::Stopped);CHECK(pedal->loopLength()==uint64_t(frames));
        pedal->setParam(BossRc5::Pedal2,1);pedal->setParam(BossRc5::Pedal2,0);CHECK(waitReady(*pedal));
        const auto out=render(*pedal,frames,silence);double error=0;
        for(int i=300;i<frames-300;++i)error=std::max(error,std::abs(out[size_t(i)]-double(float(signal(i).first))));
        CHECK_NEAR(error,0,1e-12);
        juce::var again;pedal->saveExtra(again);CHECK(again.hasProperty("looper"));
    }
}

LUTHIER_TEST(RefPedalBossRc5, wrapperResetAndReprepareKeepTheUsersLoop)
{
    Rc5Fixture f;auto pedal=f.make(48000);
    recordLoop(*pedal,4800,[](int){return std::pair<double,double>{.25,.25};});CHECK(waitReady(*pedal));
    pedal->reset();CHECK(pedal->transportState()==BossRc5::State::Stopped);CHECK(pedal->loopLength()==4800);
    pedal->prepare(48000,256,1);CHECK(pedal->transportState()==BossRc5::State::Stopped);CHECK(pedal->loopLength()==4800);
    juce::var extra;pedal->prepare(44100,256,1); // rate change: not restorable here, but still saved unchanged
    CHECK(pedal->transportState()==BossRc5::State::Empty);pedal->saveExtra(extra);CHECK(extra.hasProperty("looper"));
    CHECK(extra["looper"]["frames"].toString()=="4800");
}

LUTHIER_TEST(RefPedalBossRc5, wrapperCallbacksAndGesturesAllocateNothing)
{
    Rc5Fixture f;auto pedal=f.make(48000);pedal->setParam(BossRc5::RhythmOn,1);
    std::vector<double> l(64,.1),r(64,-.1);pedal->process(l.data(),r.data(),64);
    const auto before=luthier::tests::allocationsOnThisThread();
    for(int block=0;block<1500;++block)
    {
        if(block==10||block==400||block==700||block==1000)pedal->onFoot({true});
        if(block==11||block==401||block==701||block==1001)pedal->onFoot({false});
        if(block==1200){pedal->setParam(BossRc5::Pedal3,1);pedal->setParam(BossRc5::Pedal3,0);}
        std::fill(l.begin(),l.end(),.1);std::fill(r.begin(),r.end(),-.1);pedal->process(l.data(),r.data(),64);
        for(double x:l)if(!std::isfinite(x))CHECK(false);
    }
    CHECK(luthier::tests::allocationsOnThisThread()==before);
}

// Light stress (spec 9 #14, bounded): seeded random gestures, parameters and
// block sizes for 120 s of audio. Not the 30-minute soak.
LUTHIER_TEST(RefPedalBossRc5, wrapperSeededGestureStressStaysFiniteBoundedAndAllocationFree)
{
    Rc5Fixture f;auto pedal=f.make(48000,true,512);
    uint32_t seed=0x5c5a7e11u;auto next=[&]{seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;};
    std::vector<double> l(512),r(512);int64_t frame=0,releaseAt=-1;bool down=false,finite=true,bounded=true;
    pedal->process(l.data(),r.data(),64);
    const auto before=luthier::tests::allocationsOnThisThread();
    while(frame<48000*120)
    {
        const int n=1+int(next()%512);
        if(down && frame>=releaseAt){pedal->onFoot({false});down=false;}
        if(!down && next()%40==0){pedal->onFoot({true});down=true;const auto kind=next()%10;releaseAt=frame+(kind<7?int64_t(next()%4800):kind<9?int64_t(96000+next()%9600):int64_t(19200+next()%9600));}
        switch(next()%60)
        {
            case 0:pedal->setParam(BossRc5::Pedal2,1);pedal->setParam(BossRc5::Pedal2,0);break;
            case 1:pedal->setParam(BossRc5::Pedal3,1);pedal->setParam(BossRc5::Pedal3,0);break;
            case 2:pedal->setParam(BossRc5::LoopLevel,float(next()%1001)/1000.f);break;
            case 3:pedal->setParam(BossRc5::Reverse,float(next()%2));break;
            case 4:pedal->setParam(BossRc5::RhythmOn,float(next()%2));break;
            case 5:pedal->setParam(BossRc5::Tempo,float(next()%1001)/1000.f);break;
            case 6:pedal->setParam(BossRc5::DryMute,float(next()%2));break;
            case 7:pedal->setParam(BossRc5::Pattern,float(next()%1001)/1000.f);break;
            case 8:if(next()%8==0)pedal->reset();break;
            default:break;
        }
        for(int i=0;i<n;++i){l[size_t(i)]=.5*std::sin(double(frame+i)*.011);r[size_t(i)]=(next()%2?.3:-.3)*(i&1);}
        pedal->process(l.data(),r.data(),n);
        for(int i=0;i<n;++i){finite&=std::isfinite(l[size_t(i)])&&std::isfinite(r[size_t(i)]);bounded&=std::abs(l[size_t(i)])<=16&&std::abs(r[size_t(i)])<=16;}
        if(next()%200==0)std::this_thread::sleep_for(std::chrono::milliseconds(2)); // let the worker run
        frame+=n;
    }
    CHECK(finite);CHECK(bounded);
    CHECK(luthier::tests::allocationsOnThisThread()==before);
    const auto state=pedal->transportState();CHECK(int(state)>=0 && int(state)<=4);
    CHECK(pedal->loopLength()<=uint64_t(48000)*5400);
    CHECK((pedal->readUiMeters().faults&LooperStorage::ioFailure)==0);
}
