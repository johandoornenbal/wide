#include <stdexcept>
#include <juce_audio_utils/juce_audio_utils.h>
#include <iostream>
#include "../Source/WiderEngine.h"

namespace {
void comparisonChecks() {
    std::unique_ptr<juce::AudioProcessor> processor(createPluginFilter());
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor->createEditor());
    auto button=[&](const char* id)->juce::TextButton& {
        auto* child=editor->getChildComponent(0)->findChildWithID(id);
        if(auto* value=dynamic_cast<juce::TextButton*>(child)) return *value;
        throw std::runtime_error("Missing comparison button");
    };
    auto require=[](bool ok,const char* message) {
        if(!ok) throw std::runtime_error(message);
    };
    auto capture=[&] {
        juce::MemoryBlock bytes;processor->getStateInformation(bytes);return bytes;
    };
    auto snapshot=[&] {
        const auto bytes=capture();
        auto xml=juce::AudioProcessor::getXmlFromBinary(bytes.getData(),int(bytes.getSize()));
        require(xml!=nullptr,"Missing session XML");
        return xml;
    };
    auto setSound=[&](float value,double db) {
        processor->getParameters()[0]->setValueNotifyingHost(value);
        auto xml=snapshot();
        xml->setAttribute("matchDb",db);
        xml->setAttribute("hasMatch",true);
        juce::MemoryBlock edited;juce::AudioProcessor::copyXmlToBinary(*xml,edited);
        processor->setStateInformation(edited.getData(),int(edited.getSize()));
    };
    require(!button("blindCompare").isEnabled(),"Blind comparison requires two slots");
    setSound(.25f,-3);button("saveA").onClick();
    require(!button("blindCompare").isEnabled(),"One slot enabled blind comparison");
    setSound(.75f,4);button("saveB").onClick();
    button("blindCompare").onClick();
    const auto first=snapshot()->getIntAttribute("lastComparison");
    require(first==0 || first==1,"Invalid blind assignment");
    auto verify=[&](int slot) {
        const auto xml=snapshot();
        require(xml->getIntAttribute("lastComparison")==slot,"Wrong slot recalled");
        require(std::abs(processor->getParameters()[0]->getValue()-(slot==0?.25f:.75f))<.00001f,
                "Slot lost its parameter value");
        require(xml->getBoolAttribute("hasMatch") && std::abs(xml->getDoubleAttribute("matchDb")-(slot==0?-3.:4.))<.00001,
                "Slot lost its learned compensation");
    };
    for(int choice:{0,1,1,0,1}) {
        button(choice==0?"blindOne":"blindTwo").onClick();
        verify(first ^ choice);
        for(auto* child:editor->getChildComponent(0)->getChildren()) {
            const auto id=child->getComponentID();
            require(child->isVisible()==(id=="blindOne" || id=="blindTwo" || id=="reveal"),"Blind view leaked controls");
        }
    }
    button("reveal").onClick();
    require(button(first==0?"recallB":"recallA").getToggleState(),"Reveal lost the active slot");
    require(!button("blindOne").isVisible() && button("blindCompare").isVisible(),"Reveal did not restore the editor");
    const auto stored=capture();
    editor.reset();processor.reset(createPluginFilter());
    processor->setStateInformation(stored.getData(),int(stored.getSize()));
    editor.reset(processor->createEditor());
    require(button("blindCompare").isEnabled(),"Session lost comparison slots");
    button("recallA").onClick();verify(0);
    button("recallB").onClick();verify(1);
}
}

int main() {
    juce::ScopedJuceInitialiser_GUI init;
    try { comparisonChecks(); }
    catch(const std::exception& e) { std::cerr<<e.what()<<'\n';return 80; }

    std::unique_ptr<juce::AudioProcessor> p(createPluginFilter());
    if(p->getParameters().size()!=5 || !p->hasEditor()) return 1;
    p->setRateAndBufferSizeDetails(48000,512); p->prepareToPlay(48000,512);
    p->getParameters()[0]->setValueNotifyingHost(.7f);
    juce::MemoryBlock state; p->getStateInformation(state);
    p->getParameters()[0]->setValueNotifyingHost(.1f);
    p->setStateInformation(state.getData(),static_cast<int>(state.getSize()));
    if(std::abs(p->getParameters()[0]->getValue()-.7f)>1e-6f) return 2;
    juce::AudioBuffer<float> audio(2,512);
    for(int ch=0;ch<2;++ch) for(int i=0;i<512;++i) audio.setSample(ch,i,.4f*std::sin(i*.05f));
    juce::MidiBuffer midi; p->processBlock(audio,midi);
    if(!std::isfinite(audio.getMagnitude(0,512)) || audio.getMagnitude(0,512)<.01f) return 3;
    // With no learned gain, the wrapper must be bit-identical to the original
    // engine, including when the host block exceeds the internal scratch size.
    for(bool useDouble : {false,true}) {
        p->setProcessingPrecision(useDouble?juce::AudioProcessor::doublePrecision:juce::AudioProcessor::singlePrecision);
        std::srand(123); p->prepareToPlay(48000,1025);
        WiderEngine direct; std::srand(123); direct.reset(48000); direct.parameters((.4f+1.f)*.5f,.5f,1);
        if(useDouble) {
            juce::AudioBuffer<double> input(2,1025),expected(2,1025);
            for(int ch=0;ch<2;++ch) for(int i=0;i<1025;++i) input.setSample(ch,i,.3*std::sin(i*.07+ch));
            expected.makeCopyOf(input); double* data[]={expected.getWritePointer(0),expected.getWritePointer(1)};
            direct.processDoubleReplacing(data,data,1025); p->processBlock(input,midi);
            for(int ch=0;ch<2;++ch) for(int i=0;i<1025;++i) if(input.getSample(ch,i)!=expected.getSample(ch,i)) return 20;
        } else {
            juce::AudioBuffer<float> input(2,1025),expected(2,1025);
            for(int ch=0;ch<2;++ch) for(int i=0;i<1025;++i) input.setSample(ch,i,.3f*std::sin(i*.07f+ch));
            expected.makeCopyOf(input); float* data[]={expected.getWritePointer(0),expected.getWritePointer(1)};
            direct.processReplacing(data,data,1025); p->processBlock(input,midi);
            for(int ch=0;ch<2;++ch) for(int i=0;i<1025;++i) if(input.getSample(ch,i)!=expected.getSample(ch,i)) return 21;
        }
    }
    p->setProcessingPrecision(juce::AudioProcessor::singlePrecision); p->prepareToPlay(48000,512);
    // Exercise both meters with a sustained stereo signal before rendering.
    for(int block=0;block<280;++block) {
        for(int i=0;i<512;++i) {
            const auto phase=static_cast<float>(block*512+i);
            audio.setSample(0,i,.9f*std::sin(phase*.05f));
            audio.setSample(1,i,.22f*std::sin(phase*.031f));
        }
        p->processBlock(audio,midi);
    }
    std::unique_ptr<juce::AudioProcessorEditor> editor(p->createEditor());
    // A known 1.5x neutral output gain must learn -3.521825 dB without modifying the DSP.
    p->getParameters()[0]->setValueNotifyingHost(.5f);
    p->getParameters()[1]->setValueNotifyingHost(.5f);
    p->getParameters()[2]->setValueNotifyingHost(1.f);
    p->prepareToPlay(48000,512);
    auto* learn=dynamic_cast<juce::Button*>(editor->getChildComponent(0)->findChildWithID("learnMatch"));
    auto* reset=dynamic_cast<juce::Button*>(editor->getChildComponent(0)->findChildWithID("resetMatch"));
    if(!learn || !reset) return 10;
    learn->onClick();
    auto feed=[&](int blocks) {
        for(int block=0;block<blocks;++block) {
            for(int i=0;i<512;++i) {
                auto value=.2f*std::sin(static_cast<float>(block*512+i)*.13f);
                audio.setSample(0,i,value); audio.setSample(1,i,value*.6f);
            }
            p->processBlock(audio,midi);
        }
    };
    feed(1550);
    for(int i=0;i<512;++i) {
        auto expected=.2f*std::sin(static_cast<float>(1549*512+i)*.13f);
        if(std::abs(audio.getSample(0,i)-expected)>2e-6f) return 18;
    }
    // Compensation is fixed after learning; further processing must retain the trim.
    feed(5);
    juce::MemoryBlock learned; p->getStateInformation(learned);
    auto xml=juce::AudioProcessor::getXmlFromBinary(learned.getData(),static_cast<int>(learned.getSize()));
    if(!xml || !xml->getBoolAttribute("hasMatch") || std::abs(xml->getDoubleAttribute("matchDb")+3.521825)>.03) return 11;
    // Learned adjustment is frozen and restores in a fresh instance.
    std::unique_ptr<juce::AudioProcessor> restored(createPluginFilter());
    restored->setStateInformation(learned.getData(),static_cast<int>(learned.getSize()));
    restored->prepareToPlay(48000,512);
    juce::MemoryBlock savedAgain; restored->getStateInformation(savedAgain);
    auto copy=juce::AudioProcessor::getXmlFromBinary(savedAgain.getData(),static_cast<int>(savedAgain.getSize()));
    if(!copy || std::abs(copy->getDoubleAttribute("matchDb")+3.521825)>.03) return 12;
    // Recalled compensation also applies in double precision, across scratch boundaries.
    restored->setProcessingPrecision(juce::AudioProcessor::doublePrecision);
    restored->prepareToPlay(48000,1025);
    juce::AudioBuffer<double> precise(2,1025);
    for(int i=0;i<1025;++i) {
        precise.setSample(0,i,.2*std::sin(i*.13));
        precise.setSample(1,i,.12*std::sin(i*.13));
    }
    restored->processBlock(precise,midi);
    for(int i=0;i<1025;++i)
        if(std::abs(precise.getSample(0,i)-.2*std::sin(i*.13))>2.e-6) return 24;
    // Disabling matching restores the wet output while retaining the learned gain.
    p->getParameters()[3]->setValueNotifyingHost(0.f); feed(5);
    for(int i=0;i<512;++i) {
        auto expected=.3f*std::sin(static_cast<float>(4*512+i)*.13f);
        if(std::abs(audio.getSample(0,i)-expected)>2e-6f) return 22;
    }
    p->getParameters()[3]->setValueNotifyingHost(1.f); feed(5);
    // Relearning measures before the previous compensation, so it must learn -3.52 dB again.
    learn->onClick(); feed(1550);
    p->getStateInformation(savedAgain);
    copy=juce::AudioProcessor::getXmlFromBinary(savedAgain.getData(),static_cast<int>(savedAgain.getSize()));
    if(!copy || std::abs(copy->getDoubleAttribute("matchDb")+3.521825)>.03) return 23;
    // Recreate the editor to verify the persisted adjustment is visible immediately.
    editor.reset(p->createEditor());
    auto* display=dynamic_cast<juce::Label*>(editor->getChildComponent(0)->findChildWithID("matchReadout"));
    if(!display || !display->getText().contains("-3.5 dB")) return 13;
    // Screenshot the real learned state before clearing it.
    juce::Image image(juce::Image::ARGB,editor->getWidth(),editor->getHeight(),true);
    juce::Graphics g(image); editor->paintEntireComponent(g,true);
    juce::File target=juce::File::getCurrentWorkingDirectory().getChildFile("ui-preview.png");
    if(auto out=target.createOutputStream()) {
        out->setPosition(0); out->truncate();
        if(!juce::PNGImageFormat().writeImageToStream(image,*out)) return 8;
    }
    else return 4;
    auto saved=juce::ImageFileFormat::loadFrom(target);
    if(saved.getWidth()!=editor->getWidth() || saved.getHeight()!=editor->getHeight()) return 9;
    if(editor->getWidth()!=840 || editor->getHeight()!=810) return 5;
    int meters=0;
    for(auto* child:editor->getChildComponent(0)->getChildren()) {
        if(child->getTitle().startsWith("Output correlation")) {
            ++meters;
            if(!editor->getLocalBounds().contains(child->getBounds())) return 6;
        }
    }
    if(meters!=1) return 7;
    reset=dynamic_cast<juce::Button*>(editor->getChildComponent(0)->findChildWithID("resetMatch"));
    reset->onClick();
    auto* clearDisplay=dynamic_cast<juce::Label*>(editor->getChildComponent(0)->findChildWithID("matchReadout"));
    if(!clearDisplay || !clearDisplay->getText().contains("--")) return 19;
    feed(4);
    juce::MemoryBlock cleared; p->getStateInformation(cleared);
    auto resetXml=juce::AudioProcessor::getXmlFromBinary(cleared.getData(),static_cast<int>(cleared.getSize()));
    if(!resetXml || resetXml->getBoolAttribute("hasMatch") || resetXml->getDoubleAttribute("matchDb")!=0) return 14;
    if(p->getParameters()[0]->getValue()!=.5f || p->getParameters()[1]->getValue()!=.5f || p->getParameters()[2]->getValue()!=1) return 15;
    // Internal A/B returns the original samples after its short switching fade.
    p->getParameters()[4]->setValueNotifyingHost(1.f); feed(4);
    for(int i=0;i<512;++i) {
        auto expected=.2f*std::sin(static_cast<float>(3*512+i)*.13f);
        if(audio.getSample(0,i)!=expected || audio.getSample(1,i)!=expected*.6f) return 16;
    }
    // A legacy three-parameter session opens with no learned adjustment.
    xml->removeAttribute("matchDb"); xml->removeAttribute("hasMatch");
    for(int i=xml->getNumChildElements()-1;i>=0;--i) {
        auto* child=xml->getChildElement(i);
        if(child->getStringAttribute("id")=="original" || child->getStringAttribute("id")=="matchEnabled") xml->removeChildElement(child,true);
    }
    restored->getParameters()[4]->setValueNotifyingHost(1.f);
    juce::MemoryBlock legacy; juce::AudioProcessor::copyXmlToBinary(*xml,legacy);
    restored->setStateInformation(legacy.getData(),static_cast<int>(legacy.getSize()));
    restored->getStateInformation(savedAgain);
    copy=juce::AudioProcessor::getXmlFromBinary(savedAgain.getData(),static_cast<int>(savedAgain.getSize()));
    if(copy->getBoolAttribute("hasMatch") || restored->getParameters()[4]->getValue()>.5f) return 17;
    int sliders=0;
    for(auto* child:editor->getChildComponent(0)->getChildren()) if(auto* slider=dynamic_cast<juce::Slider*>(child)) {
        ++sliders;
        const bool mix=slider->getName()=="Dry / Wet";
        if(std::abs(slider->getMinimum()-(mix?0.:-1.))>1.e-6 || slider->getMaximum()!=1.) return 10;
        slider->setValue(mix?.25:-.4,juce::sendNotificationSync);
        const auto expected=mix?.25f:.3f;
        const int index=slider->getName()=="Width"?0:slider->getName()=="Center"?1:2;
        if(std::abs(p->getParameters()[index]->getValue()-expected)>1.e-6f) return 11;
    }
    if(sliders!=3) return 12;
    for(auto* child:editor->getChildComponent(0)->getChildren()) if(child->getComponentID()=="resetDefaults")
        if(auto* button=dynamic_cast<juce::TextButton*>(child)) button->onClick();
    for(auto* parameter:p->getParameters()) if(std::abs(parameter->getValue()-parameter->getDefaultValue())>1.e-6f) { std::cerr<<parameter->getName(40)<<": "<<parameter->getValue()<<" default "<<parameter->getDefaultValue()<<"\n"; return 25; }
    // Exercise each size, render it, and recall the selection in a fresh processor.
    auto* sizeChoice=dynamic_cast<juce::ComboBox*>(editor->getChildComponent(0)->findChildWithID("uiSize"));
    if(!sizeChoice || sizeChoice->getNumItems()!=3 || sizeChoice->getSelectedId()!=2) return 26;
    for(int id : {1,3,2}) {
        sizeChoice->setSelectedId(id,juce::sendNotificationSync);
        const float scale=id==1?.75f:id==3?1.25f:1.f;
        const int width=juce::roundToInt(840*scale),height=juce::roundToInt(810*scale);
        if(editor->getWidth()!=width || editor->getHeight()!=height) return 27;
        auto* panel=editor->getChildComponent(0);
        for(auto* child:panel->getChildren()) {
            const auto bounds=editor->getLocalArea(panel,child->getBounds());
            if(!editor->getLocalBounds().contains(bounds)) return 28;
            const auto centre=editor->getLocalPoint(child,child->getLocalBounds().getCentre());
            if(editor->getComponentAt(centre)==editor.get()) return 29;
        }
        juce::Image scaled(juce::Image::ARGB,width,height,true);
        juce::Graphics graphics(scaled); editor->paintEntireComponent(graphics,true);
        auto file=juce::File::getCurrentWorkingDirectory().getChildFile("ui-size-"+juce::String(id)+".png");
        if(auto stream=file.createOutputStream()) {
            stream->setPosition(0); stream->truncate();
            if(!juce::PNGImageFormat().writeImageToStream(scaled,*stream)) return 30;
        } else return 31;
        juce::MemoryBlock sized; p->getStateInformation(sized);
        restored->setStateInformation(sized.getData(),static_cast<int>(sized.getSize()));
        std::unique_ptr<juce::AudioProcessorEditor> recalled(restored->createEditor());
        if(recalled->getWidth()!=width || recalled->getHeight()!=height) return 32;
        auto* recalledChoice=dynamic_cast<juce::ComboBox*>(recalled->getChildComponent(0)->findChildWithID("uiSize"));
        if(!recalledChoice || recalledChoice->getSelectedId()!=id) return 33;
    }
    // Older sessions have no size property and open at the original dimensions.
    copy->removeAttribute("uiSize");
    juce::MemoryBlock oldSize; juce::AudioProcessor::copyXmlToBinary(*copy,oldSize);
    restored->setStateInformation(oldSize.getData(),static_cast<int>(oldSize.getSize()));
    std::unique_ptr<juce::AudioProcessorEditor> legacyEditor(restored->createEditor());
    if(legacyEditor->getWidth()!=840 || legacyEditor->getHeight()!=810) return 34;
    editor.reset(); p->releaseResources();
    std::cout<<"Parameter state round-trip, stereo processing, and editor render passed\n";
}
