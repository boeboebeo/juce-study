/*
    PluginProcessor.cpp
    
    - Limiter.cpp 가 실제 오디오 신호를 처리하는 DSP 엔진이라면
    - PluginProcessor.cpp는 그 DSP 엔진을 JUCE 플러그인 시스템과 연결, 관리하는 역할
    
 */


#include "PluginProcessor.h"
#include "PluginEditor.h"


//===========================================================================
LimiterAudioProcessor::LimiterAudioProcessor()
    : AudioProcessor (BusesProperties()
                        .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                        .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMETERS", createParameterLayout())
        //apvts 초기화
{
}

LimiterAudioProcessor::~LimiterAudioProcessor() = default;

//===========================================================================
juce::AudioProcessorValueTreeState::ParameterLayout LimiterAudioProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    // Input gain pushes the signal into the (fixed) ceiling. This is how most
    // modern limiters expose "threshold": more input gain = more limiting.
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        "inputGain", "Input Gain",
        juce::NormalisableRange<float> (0.0f, 24.0f, 0.1f), 0.0f));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        "ceiling", "Ceiling",
        juce::NormalisableRange<float> (-12.0f, 0.0f, 0.1f), -1.0f));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        "release", "Release",
        juce::NormalisableRange<float> (5.0f, 1000.0f, 1.0f, 0.4f), 100.0f));
        //0.4f : skew 값
        //파라미터의 정규화된 값과 실제 값 사이의 매핑 곡선을 조정함
    
    //ON : ceiling is a TRUE-peak ceiling(dBTP)
    //OFF : ceiling applies to sample values (dBFS)
    
    params.push_back (std::make_unique<juce::AudioParameterBool> ("truePeak", "True Peak", true));
    
    //ON : the integrated LUFS restarts when playback starts or the playhead jumps
    params.push_back (std::make_unique<juce::AudioParameterBool> ("lufsAutoReset", "LUFS Auto Reset", true));

    return { params.begin(), params.end() };
}

//===========================================================================
void LimiterAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
    //오디오 처리전 필요한 환경을 설정하는 함수
    //오디오 시작 전이나, DAW 가 오디오 환경설정을 재설정할때 JUCE 의 prepareToPlay()를 다시 호출함
    //(ex. sample rate 변경, lookahead 변경 등)
{
    limiter.prepare (sampleRate, samplesPerBlock, getTotalNumInputChannels());
        //limiter 초기화
    
    loudnessMeter.prepare(sampleRate, getTotalNumInputChannels());
    transportDetector.reset();

    // The lookahead delays the audio, so the host must compensate (PDC).
    setLatencySamples (limiter.getLatencySamples());
    
        //.getLatencySamples() : limiter 가 발생시키는 지연 샘플 수를 가져옴
        //setLatencySamples (...) : 를 통해 DAW 에 해당 지연을 알려줌
        //=> 그러면 DAW 가 다른 트랙들의 재생시점을 조정해서    전체적인 시간 정렬을 맞춘다.
    
    DBG("Reported latency = " << getLatencySamples());
    DBG ("fs=" << sampleRate << " reported=" << limiter.getLatencySamples());

    updateLimiterParameters();
}

void LimiterAudioProcessor::releaseResources()
{
}

bool LimiterAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
    //지원하는 오디오 채널 구성 확인
{
    return layouts.getMainOutputChannelSet() == layouts.getMainInputChannelSet()
        && ! layouts.getMainOutputChannelSet().isDisabled();
}

//===========================================================================
void LimiterAudioProcessor::updateLimiterParameters()
{
    limiter.setInputGain (apvts.getRawParameterValue ("inputGain")->load());
    limiter.setCeiling   (apvts.getRawParameterValue ("ceiling")->load());
    limiter.setRelease   (apvts.getRawParameterValue ("release")->load());
    limiter.setTruePeakLimiting (apvts.getRawParameterValue ("truePeak")->load() > 0.5f);
}

void LimiterAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer,
                                           juce::MidiBuffer& /*midiMessages*/)
    //실제 오디오 처리! => DAW 가 오디오블록을 전달하면 이 함수가 호출된다.
    //별도의 오디오 버퍼를 복사해서 또 만드는게 아니고, DAW가 전달한 버퍼를 직접 다룸

    //private: Limiter limiter; 로 만들어둔 limiter 객체
    //아래의 limiter.processBlock(buffer); 라는 코드를 실행하면 limiter 객체에 속한 Limiter::processBlock() 함수가 호출되는것
        // 그 함수의 구현은 Limiter.cpp에 작성되어있다.
        // private 선언이 되어있지만, LimiterAudioProcessor 클래스 내부에 작성된 멤버함수인 processBlock()에는 접근가능
{
    juce::ScopedNoDenormals noDenormals;

    updateLimiterParameters();
    limiter.processBlock (buffer);
        //limiter.processBlock(buffer)가 원본 버퍼를 직접 수정함
        //따라서 함수가 끝나면 buffer 에는 처리된 오디오가 들어있고, DAW 는 이 결과를 출력함
    
        //& buffer : 이렇게 AudioBuffer 를 참조했기 때문에 buffer.getWrtiePointer[][] 이 코드가 실행된다면 버퍼 안에 저장된 해당 샘플의 값 자체가 변경됨 (입력 받은 버퍼를 직접 수정하는 방식)
    
    //LUFS : measure what leaves the limiter (the meter only read the buffer)
    if (transportRequestsLoudnessReset (buffer.getNumSamples()))
        loudnessMeter.requestIntegratedReset();
    
    loudnessMeter.process(buffer);
    
    
}


//==================================================
//Asks the host where the transport is. the detector decides; this function only translated the JUCE types (JUCE 7 or newer: audioPlayHead::getPosition()).
bool LimiterAudioProcessor::transportRequestsLoudnessReset(int numSamples)
{
    bool playing = false;
    bool hasPosition = false;
    juce::int64 position = 0;
    
    if (auto* playHead = getPlayHead())
        //getPlayHead() : JUCE 제공함수
        //juce::AudioPlayHead 객체를 가리키는 메모리주소를 반환 -> auto*가 반환된 자료형을 juce::AudioPlayHead*로 추론 -> playHead 변수에 그 주소값을 저장
        //nullptr 이 아니면, true (유효한 반환값을 반환하면)
        //playHead 라는 포인터변수가 사용하는 메모리공간에 juce::AudioPlayHead라는 객체의 주소값이 들어있음 (playHead 변수안에 저장된 주소값을 따라가면 그 객체가 실제로 존재하는 메모리 주소임)
        //juce::AudioPlayHead를 통해 재생정보를 조회하는 구조 
    {
        if (auto info = playHead->getPosition())
            //호스트가 정보제공하는지, 정보 존재 먼저 검사 -> 정보가 있다면
        {
            playing = info->getIsPlaying();
            //재생중 : True / 정지중 : False
            
            if (auto timeInSamples = info->getTimeInSamples())
            {
                position = *timeInSamples;
                //DAW 현재 재생위치를 샘플단위로 가져옴
                //ex.position = 48000 * 10 = 480000
                //(재생위치가 10초라면)
                hasPosition = true;
            }
        }
    }
    
    // the detector must see every block. so it runs even when auto-reset is switched off
    const bool restart = transportDetector.update (playing, hasPosition, position, numSamples);
    //LoudnessMeter 의 TrasnportResetDetector 와 연결
    
    return restart && apvts.getRawParameterValue ("lufsAutoReset")->load() > 0.5f;
    //restart 필용여부 + autoResetEnabled (사용자가 플러그인에서 자동 초기화를 활성화했는지?) => 둘다 만족한다면 true -> 0.5f 보다 크면 활성화된것으로 판단
    //초기화 여부 판단하고, bool 을 반환하는 함수
    //DAW는 재생상태와 위치정보만 제공하고, 플러그인이 그 정보를 해석해서 restart 를 만들어내는 구조이다.
    
    //lufsAutoReset 이라는 파라미터의 현재값을 0.0f, 1.0f 으로 불러오는데, 각각 자동리셋 off, on 을 의미하기 때문에 그것으로 구분삼음 
}

//===========================================================================
void LimiterAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml (state.createXml());
    copyXmlToBinary (*xml, destData);
        //XML 형태로 변환 후 저장
}

void LimiterAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState (getXmlFromBinary (data, sizeInBytes));

    if (xmlState != nullptr && xmlState->hasTagName (apvts.state.getType()))
        apvts.replaceState (juce::ValueTree::fromXml (*xmlState));
}

//===========================================================================
juce::AudioProcessorEditor* LimiterAudioProcessor::createEditor()
    //GUI 생성
{
    return new LimiterAudioProcessorEditor (*this);
}

//===========================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
    //DAW 가 플러그인을 로드할때 JUCE 가 이 함수를 통해서 Processor 객체를 생성할 수 있음
{
    return new LimiterAudioProcessor();
}
