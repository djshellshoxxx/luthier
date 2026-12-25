// OWNER: WP17
#include "BoardRoot.h"
#include "BoardLayout.h"
#include "../Theme.h"
#include "../../ReferencePedals/ReleaseCatalogue.h"
#include "../AnimationPolicy.h"
#include "../../PluginProcessor.h"
#include "../../ReferencePedals/Midi/MidiRouter.h"
#include "BoardMidiPanel.h"
#include "ReferenceSearch.h"
namespace luthier::reference
{
BoardRoot::BoardRoot(BoardModel& m,LuthierAudioProcessor* p):model(m),processor(p),canvas(m,p?&p->getState():nullptr),browser(m)
{
    setWantsKeyboardFocus(true);setTitle("Pedalboard");setFocusContainerType(FocusContainerType::focusContainer);
    viewport.setViewedComponent(&canvas,false);viewport.setScrollBarsShown(true,true);viewport.setScrollBarThickness(12);
    viewport.onZoom=[this](float factor,juce::Point<float> cursor)
    {
        const auto oldZoom=zoom;const auto oldPos=viewport.getViewPosition().toFloat();zoomTo(zoom*factor);
        const auto next=(oldPos+cursor)*(zoom/oldZoom)-cursor;viewport.setViewPosition(next.roundToInt());saveView();
    };
    toolbarViewport.setViewedComponent(&toolbar,false);toolbarViewport.setScrollBarsShown(false,true);toolbarViewport.setScrollBarThickness(10);
    for(auto* c:std::array<juce::Component*,4>{&viewport,&toolbarViewport,&browser,&status})addAndMakeVisible(c);
    for(int i=0;i<7;++i)style.addItem(toString((BoardStyle)i),i+1);style.setTitle("Board style");

    for(int i=0;i<4;++i)mode.addItem(toString((Mode)i),i+1);mode.setTitle("Routing mode");
    mix.setSliderStyle(juce::Slider::LinearHorizontal);mix.setTextBoxStyle(juce::Slider::TextBoxRight,false,52,20);mix.setRange(0,1,.001);mix.setDoubleClickReturnValue(true,1);mix.setTitle("Board wet/dry mix");mix.setTooltip("Universal wet/dry mix. Double click: 100% wet.");mix.textFromValueFunction=[](double n){return juce::String((int)std::round(n*100))+"% wet";};
    mixLaw.addItem("Equal power",1);mixLaw.addItem("Linear mix",2);mixLaw.addItem("Third law",3);mixLaw.setTitle("Mix law");
    tempo.setRange(20,300,.1);tempo.setSliderStyle(juce::Slider::LinearHorizontal);tempo.setTextBoxStyle(juce::Slider::TextBoxRight,false,88,20);tempo.setTextValueSuffix(" BPM");tempo.setTitle("Board tempo BPM");

    add.onClick=[this]{showAddMenu();};undo.onClick=[this]{model.undo();};redo.onClick=[this]{model.redo();};
    style.onChange=[this]{if(!refreshing)model.apply(cmd::SetStyle{(BoardStyle)(style.getSelectedId()-1)});};
    mode.onChange=[this]{if(!refreshing&&!modeAttachment)model.apply(cmd::SetMode{(Mode)(mode.getSelectedId()-1)});};
    mixLaw.onChange=[this]{if(!refreshing&&!mixLawAttachment)model.apply(cmd::SetMixLaw{(MixLaw)(mixLaw.getSelectedId()-1)});};
    mix.onDragStart=[this]
    {
        ++mixGesture;
        if(learn.getToggleState()&&processor)
        {
            learnBoard=true;learnId=InstanceId::null();learnParam=0;learnContinuous=true;learnStart=juce::Time::getMillisecondCounterHiRes();
            processor->getEngine().getReferencePedals().midi().armLearn({0xff,0,true});
            status.setText("Waiting for MIDI for board wet/dry mix; Escape cancels",juce::dontSendNotification);startTimerHz(10);
        }
    };mix.onValueChange=[this]{if(!refreshing&&!mixAttachment)model.apply(cmd::SetMix{(float)mix.getValue(),mixGesture});};
    enabled.onClick=[this]{if(!refreshing&&!enabledAttachment)model.apply(cmd::SetBoardEnabled{enabled.getToggleState()});};
    tempo.onValueChange=[this]{if(!refreshing&&!tempoAttachment)model.apply(cmd::SetBoardParam{"tempoBpm",tempo.getValue()});};
    if(processor)
    {
        canvas.setMeterSource([this](int slot){return processor->getEngine().getReferencePedals().readPedalMeters(slot);});
        const juce::ScopedValueSetter<bool> initialising(refreshing,true);
        auto& state=processor->getState();mix.setComponentID("ref_board_mix");tempo.setComponentID("ref_board_tempo_bpm");enabled.setComponentID("ref_board_enabled");mode.setComponentID("ref_board_mode");mixLaw.setComponentID("ref_board_mix_law");
        if(state.getParameter("ref_board_mode"))modeAttachment=std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(state,"ref_board_mode",mode);
        if(state.getParameter("ref_board_mix_law"))mixLawAttachment=std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(state,"ref_board_mix_law",mixLaw);
        if(state.getParameter("ref_board_mix"))mixAttachment=std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(state,"ref_board_mix",mix);
        if(state.getParameter("ref_board_enabled"))enabledAttachment=std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(state,"ref_board_enabled",enabled);
        if(state.getParameter("ref_board_tempo_bpm"))tempoAttachment=std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(state,"ref_board_tempo_bpm",tempo);
    }
    mix.textFromValueFunction=[](double n){return juce::String((int)std::round(n*100))+"% wet";};mix.setDoubleClickReturnValue(true,1.);
    cables.onClick=[this]{canvas.setCables(cables.getToggleState());saveView();};
    fit.onClick=[this]{zoomTo(BoardLayout::fitZoom(viewport.getLocalBounds(),canvas.getLocalBounds()));};minus.onClick=[this]{zoomTo(zoom-.1f);};plus.onClick=[this]{zoomTo(zoom+.1f);};
    keepOnTop.onClick=[this]{if(auto* w=findParentComponentOfClass<juce::DocumentWindow>())w->setAlwaysOnTop(keepOnTop.getToggleState());};
    dock.onClick=[this]{if(onDock)onDock();};popout.onClick=[this]{if(onPopout)onPopout();};settings.onClick=[this]{showSettings();};
    learn.onClick=[this]{statusError.clear();canvas.setLearn(learn.getToggleState());if(!learn.getToggleState()){learnId=InstanceId::null();learnBoard=false;if(!pendingView)stopTimer();if(processor)processor->getEngine().getReferencePedals().midi().cancelLearn();}status.setText(learn.getToggleState()?"Learn: click a control, then send MIDI CC / velocity / aftertouch / pitch bend":"MIDI learn cancelled",juce::dontSendNotification);};
    canvas.onLearn=[this](auto id,int param,bool continuous)
    {
        statusError.clear();
        if(!processor){status.setText("MIDI input unavailable",juce::dontSendNotification);return;}
        const auto instance=model.getInstance(id);if(!instance)return;
        if(param<0){param=PedalRegistry::laneMap(instance->modelId.c_str()).engageParam;if(param<0){status.setText("This pedal has no learnable engage descriptor",juce::dontSendNotification);return;}}
        learnBoard=false;learnId=id;learnParam=param;learnContinuous=continuous;learnStart=juce::Time::getMillisecondCounterHiRes();
        processor->getEngine().getReferencePedals().midi().armLearn({(uint8_t)instance->slot,(uint16_t)param,continuous});
        status.setText("Waiting for MIDI for "+juce::String(instance->modelId)+"; Escape cancels",juce::dontSendNotification);startTimerHz(10);
    };
    canvas.onError=[this](const auto& text){showError(text);};
    canvas.onFocus=[this](PedalView& p){const juce::ScopedValueSetter<bool> focusUpdate(settingFocus,true);model.setMidiFocus(p.id());auto bounds=p.getBounds();auto* focused=juce::Component::getCurrentlyFocusedComponent();if(focused&&p.isParentOf(focused))bounds=canvas.getLocalArea(focused,focused->getLocalBounds());const auto r=bounds.toFloat()*zoom;auto pos=viewport.getViewPosition();if(r.getX()<pos.x+24)pos.x=(int)r.getX()-24;else if(r.getRight()>pos.x+viewport.getViewWidth()-24)pos.x=(int)r.getRight()-viewport.getViewWidth()+24;if(r.getY()<pos.y+24)pos.y=(int)r.getY()-24;else if(r.getBottom()>pos.y+viewport.getViewHeight()-24)pos.y=(int)r.getBottom()-viewport.getViewHeight()+24;viewport.setViewPosition(juce::jmax(0,pos.x),juce::jmax(0,pos.y));};
    const auto ui=BoardUiState::read(model.getBoardSettings().ui);cables.setToggleState(ui.cables,juce::dontSendNotification);canvas.setCables(ui.cables);zoomTo(ui.zoom);viewport.setViewPosition(ui.scrollX,ui.scrollY);
    viewport.onScroll=[this]{saveView();};
    model.addListener(this);refresh();
}
BoardRoot::~BoardRoot(){settingsPopup.close();canvas.setMeterSource({});canvas.cancelDrag();canvas.onError=nullptr;canvas.closeInspectors();canvas.onFocus=nullptr;canvas.onLearn=nullptr;viewport.onScroll=nullptr;stopTimer();flushView();model.removeListener(this);toolbarViewport.setViewedComponent(nullptr,false);viewport.setViewedComponent(nullptr,false);}
void BoardRoot::refresh()
{
    const juce::ScopedValueSetter<bool> guard(refreshing,true);const auto s=model.getBoardSettings();
    style.setSelectedId((int)s.style+1,juce::dontSendNotification);if(!modeAttachment)mode.setSelectedId((int)s.mode+1,juce::dontSendNotification);if(!mixLawAttachment)mixLaw.setSelectedId((int)s.mixLaw+1,juce::dontSendNotification);
    if(!mixAttachment)mix.setValue(s.mix,juce::dontSendNotification);if(!enabledAttachment)enabled.setToggleState(s.enabled,juce::dontSendNotification);if(!tempoAttachment)tempo.setValue(s.tempoBpm,juce::dontSendNotification);
    undo.setEnabled(model.canUndo());redo.setEnabled(model.canRedo());browser.refresh();const auto info=model.getTopologyInfo();
    if(!savingView&&!settingFocus)statusError.clear();
    status.setText(statusError.isNotEmpty()?statusError:juce::String(model.getInstanceCount())+" pedals | latency "+juce::String(info.latencyTotal)+" samples | "+info.note,juce::dontSendNotification);
    status.setColour(juce::Label::textColourId,statusError.isNotEmpty()?Palette::warning:Palette::textPrimary);layoutContent();
}
void BoardRoot::saveView()
{
    pendingView=true;viewChangedAt=juce::Time::getMillisecondCounterHiRes();
    if(isShowing())startTimerHz(10);else flushView();
}
void BoardRoot::flushView()
{
    pendingView=false;
    auto s=BoardUiState::read(model.getBoardSettings().ui);s.zoom=zoom;s.scrollX=viewport.getViewPositionX();s.scrollY=viewport.getViewPositionY();s.cables=cables.getToggleState();
    const juce::ScopedValueSetter<bool> saving(savingView,true);model.setUiState(s.write(model.getBoardSettings().ui));
}
void BoardRoot::zoomTo(float z){zoom=juce::jlimit(.5f,2.f,z);canvas.setTransform(juce::AffineTransform::scale(zoom));zoomLabel.setText(juce::String((int)(zoom*100))+"%",juce::dontSendNotification);saveView();}
void BoardRoot::setCompact(bool b){compact=b;resized();}
void BoardRoot::resized()
{
    settingsPopup.close();canvas.closeInspectors();layoutContent();
}
void BoardRoot::showError(const juce::String& text)
{
    statusError=text;status.setText(text,juce::dontSendNotification);status.setColour(juce::Label::textColourId,Palette::warning);layoutContent();
}
void BoardRoot::layoutContent()
{
    auto r=getLocalBounds();
    const auto layout = BoardLayout::toolbar (r.getWidth(), compact);
    const std::array<juce::Component*, 19> toolbarControls {
        &style, &add, &undo, &redo, &mode, &enabled, &mix, &mixLaw, &tempo, &learn,
        &cables, &fit, &minus, &zoomLabel, &plus, &settings, &dock, &popout, &keepOnTop
    };
    if (toolbar.getNumChildComponents() == 0)
        for (auto* control : toolbarControls)
            toolbar.addAndMakeVisible (*control);
    static_assert (std::tuple_size_v<decltype (toolbarControls)> == BoardLayout::Toolbar::widths.size());
    for (size_t i = 0; i < toolbarControls.size(); ++i)
        toolbarControls[i]->setBounds (layout.controls[i]);
    toolbar.setSize (layout.width, layout.height);
    const int scrollbar = layout.width > r.getWidth() ? toolbarViewport.getScrollBarThickness() : 0;
    toolbarViewport.setBounds (r.removeFromTop (layout.height + scrollbar));
    status.setVisible(statusError.isNotEmpty()||(getHeight()>=360&&!compact));status.setBounds(status.isVisible()?r.removeFromBottom(20):juce::Rectangle<int>());
    const bool showBrowser=!compact&&getWidth()>=760;browser.setVisible(showBrowser);if(showBrowser)browser.setBounds(r.removeFromLeft(200));viewport.setBounds(r);
}
void BoardRoot::paint(juce::Graphics& g){AnimationPolicy::notePaint(*this);g.fillAll(Palette::backgroundDeep);}
void BoardRoot::showAddMenu()
{
    juce::PopupMenu menu;std::vector<std::string> ids;for(const auto* d:PedalRegistry::all()){if(!ReleaseCatalogue::offers(*d))continue;ids.emplace_back(d->modelId);menu.addItem((int)ids.size(),d->displayName,model.getInstanceCount()<kMaxSlots);}
    juce::Component::SafePointer<BoardRoot> self(this);menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&add),[self,ids](int n){if(self&&n>0&&n<=(int)ids.size())self->model.apply(cmd::Add{ids[(size_t)n-1]});});
}
void BoardRoot::openSettings(){if(!settingsPopup.isOpen())showSettings();}
void BoardRoot::showSettings(){if(settingsPopup.isOpen()){settingsPopup.close();return;}auto panel=std::make_unique<BoardMidiPanel>(model,processor?&processor->getState():nullptr);juce::Component::SafePointer<BoardRoot> safe(this);panel->onClose=[safe]{juce::MessageManager::callAsync([safe]{if(safe)safe->settingsPopup.close(true);});};settingsPopup.open(std::move(panel),*this,settings);}
void BoardRoot::visibilityChanged(){if(!isShowing()){settingsPopup.close();canvas.cancelDrag();canvas.closeInspectors();stopTimer();if(processor)processor->getEngine().getReferencePedals().midi().cancelLearn();learnId=InstanceId::null();learnBoard=false;learn.setToggleState(false,juce::dontSendNotification);canvas.setLearn(false);saveView();}}
void BoardRoot::timerCallback()
{
    const auto now=juce::Time::getMillisecondCounterHiRes();
    if(pendingView&&now-viewChangedAt>=500)flushView();
    if(!processor||(!learnBoard&&learnId.isNull())){if(!pendingView)stopTimer();return;}
    if(juce::Time::getMillisecondCounterHiRes()-learnStart>20000){processor->getEngine().getReferencePedals().midi().cancelLearn();learnId=InstanceId::null();learnBoard=false;status.setText("MIDI learn timed out",juce::dontSendNotification);if(!pendingView)stopTimer();return;}
    midi::LearnCapture capture;if(processor->getEngine().getReferencePedals().midi().pollLearn(capture)&&capture.valid)
    {
        auto binding=new juce::DynamicObject();binding->setProperty("instanceId",learnId.toString());const auto instance=model.getInstance(learnId);const auto* desc=instance?PedalRegistry::find(instance->modelId.c_str()):nullptr;
        if(!learnBoard&&(!desc||learnParam<0||learnParam>=desc->numParams)){if(!pendingView)stopTimer();learnId=InstanceId::null();learnBoard=false;return;}
        int nextId=1;const auto currentMidi=model.getBoardSettings().midi;
        if(const auto* bindings=currentMidi.getProperty("bindings",juce::var()).getArray())for(const auto& b:*bindings)nextId=juce::jmax(nextId,1+(int)b.getProperty("id",0));
        if(nextId>65535){status.setText("MIDI mapping capacity reached",juce::dontSendNotification);if(!pendingView)stopTimer();learnId=InstanceId::null();learnBoard=false;return;}
        binding->setProperty("id",nextId);binding->setProperty("instanceId",learnBoard?juce::String("board"):learnId.toString());binding->setProperty("paramId",learnBoard?"ref_board_mix":desc->params[learnParam].id);binding->setProperty("chan",capture.chan);
        auto* src=new juce::DynamicObject();src->setProperty("type",(int)capture.type);src->setProperty("num",capture.num);binding->setProperty("src",juce::var(src));
        const auto result=model.apply(cmd::SetMidiBinding{cmd::SetMidiBinding::Op::Add,juce::var(binding)});learnId=InstanceId::null();learnBoard=false;if(!pendingView)stopTimer();if(result)status.setText("MIDI mapping captured",juce::dontSendNotification);
    }
}
bool BoardRoot::keyPressed(const juce::KeyPress& key)
{
    const auto mods=key.getModifiers();const int c=key.getKeyCode();
    if(mods.isCommandDown())
    {
        if(mods.isShiftDown()&&(c=='B'||c=='b')){if(onToggle)onToggle();return true;}
        if(c=='Z'||c=='z'){if(mods.isShiftDown())model.redo();else model.undo();return true;}if(c=='Y'||c=='y'){model.redo();return true;}
        if(c=='F'||c=='f'){if(browser.isVisible())browser.focusSearch();else showAddMenu();return true;}
        if(c=='L'||c=='l'){learn.triggerClick();return true;}if(c=='0'){fit.triggerClick();return true;}if(c=='='||c=='+'){zoomTo(zoom+.1f);return true;}if(c=='-'){zoomTo(zoom-.1f);return true;}
    }
    if(c==juce::KeyPress::escapeKey)
    {
        if(canvas.cancelDrag())return true;
        if(settingsPopup.isOpen()){settingsPopup.close(true);return true;}
        if(!learnId.isNull()||learnBoard)
        {if(processor)processor->getEngine().getReferencePedals().midi().cancelLearn();learnId=InstanceId::null();learnBoard=false;if(!pendingView)stopTimer();status.setText("Learn: select another control; Escape exits",juce::dontSendNotification);return true;}
        if(learn.getToggleState()){learn.setToggleState(false,juce::dontSendNotification);canvas.setLearn(false);return true;}
        if(onReturnFocus)onReturnFocus();return true;
    }
    return false;
}
}

namespace luthier::reference {
namespace {
juce::Component* hostControlIn(juce::Component& parent,const juce::String& id)
{
    if(parent.getComponentID()==id)return &parent;
    for(auto* child:parent.getChildren())if(auto* result=hostControlIn(*child,id))return result;
    return nullptr;
}
}
juce::Component* BoardRoot::findHostControl(const juce::String& id)
{
    const auto target=resolveSearchTarget(model,id);if(!target.recognized||!target.available)return nullptr;
    if(target.slot>=0){if(auto* view=canvas.viewFor(target.instance))return view->findHostControl(id);return nullptr;}
    return hostControlIn(*this,id);
}
juce::Component* BoardRoot::revealHostControl(const juce::String& id)
{
    const auto target=resolveSearchTarget(model,id);if(!target.recognized||!target.available)return nullptr;
    canvas.closeInspectors();
    if(target.slot>=0){settingsPopup.close();if(auto* view=canvas.viewFor(target.instance))return view->revealHostControl(id);return nullptr;}
    if(target.surface==ReferenceSearchTarget::Surface::settings)openSettings();else settingsPopup.close();
    return hostControlIn(*this,id);
}
}
