/*
 Limiter.h
 
 Signal flow (per sample):
    
    input * inputGain
        |
        +--> delay line (lookahead) -------------------------+
        |                                                    |
        +--> stereo-linked peak detector                     |
        |
        required gain g[n] = min(1, ceiling/peak)
        |
        release stage r[n] = (instant down, exponential up)
        |
        sliding MINIMUM over the lookahead window m[n]
            // 큰 피크를 제한하기 위해 gain 을 0.5까지 낮췄다면,
            // 그 피크가 실제 출력될때까지 gain 이 너무 빨리 회복되지 않도록 낮은 값 유지함
            // (release 때문에 gain 이 회복되기 시작하면 lookahead 라는 delay 때문에 시점이 다름, 그 딜레이 샘플들 각각의 g[n] 중 제일 작은 걸 선택)
        |
        moving AVERAGE over the lookahead window s[n]-------+
            // gain 변화를 부드럽게 만듦
                                                            |
                                                            |
                                                         output (<-ceiling)
 
                            **output -> TruepeakDetector -> dBTP meter
 
    lookahead : L
    - The audio is delayed by L samples,
    - 출력시점 n 에 나오는 오디오는 L 의 영향으로 과거샘플 x[n - L]임.
 
    the gain ramp is spread over(-에 분산하다) the lookahead window, the
    attack is "as fast as the lookahead allows" and is not a separate user parameter.
 
 */


#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <vector>
#include "TruePeakDetector.h"


// O(1) amortised sliding-window minimum (monotonic deque in a ring buffer).
// 샘플당 amortised O(1) -> 전체작업량은 입력 샘플 수 에 비례함 => 전체작업량 = O(N)
// monotonic deque : 양쪽 끝에서 넣고 빼는게 가능한 자료구조.
// 근데 monotonic 이기 때문에 값의 순서를 유지함
class SlidingMinimum
{
public:
    //멤버 함수
    void prepare (int newWindowSize);
    void reset();
    float process (float x);
        //.cpp 파일 내부에서 slidingMin.process(releaseState)라는 함수를 사용함
        //거기서의 releaseState 가 곧 매개변수 x가 되는 것
    
    
private:
    //멤버변수들
    int windowSize = 1;
    int capacity = 2;
        //이건 그냥 초기값일 뿐이고, SlidingMinimum::prepare 에서 값 새로 받아서 갱신함
    int head = 0;   //position of the front (oldest, smallest) element
    int count = 0;  //number of elements currently stored
    juce::int64 sampleCounter = 0;
    
    std::vector<float> values;
    std::vector<juce::int64> indices;  //index (인덱스)
        //juce::int64 <- 64비트 정수형 데이터
        //std::vector 라는 클래스의 assign 함수로 .cpp 파일에서 벡터를 실제로 만들고 -> 초기화함
        //실제 데이터는 두개의 벡터에 따로 저장하지만, 논리적으로는 하나의 덱(Deque) 처럼 관리함
};


class Limiter
{
public:
    static constexpr float lookaheadMs = 5.0f;
        //우선 lookaheadMs 를 5.0f 으로 고정(240samples)
        //실제 리미터에서는 사용자가 선택할 값
        //static : 클래스의 모든 객체가 공유하는 클래스 변수임
        //constexpr : 컴파일 할때 고정되는 상수 (바꿀수없음)
    //L : 큰 피크가 오기 L 샘플 전부터 게인을 조금씩 내려서 피크가 출력될때 정확히 목표 게인에 도달시킴
    //L이 없으면 게인이 1.0 → 0.5로 한 샘플 만에 꺾여서 소리가 깨짐
    
    void prepare (double sampleRate, int maximumBlockSize, int numChannels);
    void reset();
    
    void setInputGain (float newInputGainDb);
    void setCeiling (float newCeilingDb);
    void setRelease (float newReleaseMs);
    //true peak on/off toggle 추가
    void setTruePeakLimiting (bool shouldBeOn) noexcept { truePeakLimiting = shouldBeOn; }
    
    //fixed after prepare(); 호스트 DAW에 getLatencySamples()를 통해 알려줘야 함
    //DAW가 PDC하거나 할때 필요함
    int getLatencySamples() const noexcept {
//DBG("getLatencySamples = " << lookaheadSamples);
        return audioDelaySamples; }
    //얘는 .cpp 에서 따로 정의안하고, 함수 내용 그냥 들어있음 (inline)
    //lookaheadSamples라는 변수는 private 변수이기 때문에 클래스 외부에서는 직접 접근할 수 없음 ex. limiter.lookaheadSamples <- 이렇게 접근 불가 (이렇게 하면 그 설정을 외부에서 limiter.lookaheadSamples = 5000; 이렇게 바꿔버릴 수도 있으니까)
    //public 으로 공개된 함수를 통해 접근해야한다. ex. limiter.getLatencySamples(); <- 이렇게 접근해야함(이렇게 getter 를 사용하면 외부에서 값을 읽을수만 있고 직접 변경할 수는 없음)
    
    void processBlock (juce::AudioBuffer<float>& buffer);
    
    //최근 처리한 오디오블록중에서 가장 큰 gain reduction 값을 dB(음수)로 변환함
    float getCurrentGainReductionDb() const noexcept { return currentGrDb.load(); }
        //currentGrDb 값을 원자적인 변수(currentGrDb) 상태로 읽어옴
        //.. 이 코드 다시 보기 (.cpp 이후에 다시보기)
    
    //20261127 추가한 부분 - truepeak 관련
    float consumeOutputTruePeak() noexcept { return outputTruePeak.exchange(0.0f); }
    
private:
    void updateReleaseCoefficient();
        //사용자가 아래의 세 파라미터를 바꾸면 이걸 호출해 releaseCoeff 다시 계산
    
    double fs = 44100.0;
    int numChannels = 2;
    int lookaheadSamples = 1;
    int audioDelaySamples = 1; //A = L + D + H
    
    //Parameters (사용자가 직접 조절하는)
    float inputGainDb = 0.0f;
    float ceilingDb = -1.0f;
    float releaseMs = 100.0f;
    bool truePeakLimiting = true;
        // ON : 4x oversampled detection
        // OFF : sample-peak detection
    
    //내부처리에 필요한 변수들
    float ceilingLinear = 1.0f;
    float releaseCoeff = 0.0f;
    
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> inputGainSmoothed;
    //juce::SmoothedValue : juce 가 제공하는 값 보간 클래스
    //<매개변수 1, 2>에서 1 : 이 클래스가 사용할 자료형(float)
    //2는 계산방식(juce::ValueSmoothingTypes::Multiplicative)
    //사용자가 값을 갑자기 움직일때 click 이 생기는데, 그걸 방지하기 위해서 목표값까지 여러 샘플에 걸쳐서 이동하게 해주는 juce class
    
    //Lookahead audio delay (one ring buffer per channel,
    //size = lookahead + 1)
    std::vector<std::vector<float>> delayBuffers;
        //벡터 안에 벡터(채널마다 별도의 딜레이 버퍼를 만들기 위함)
        //float 벡터를 여러개 저장하는 벡터
    int delayWritePos = 0;
        //함수 내에서 ++1하여서 그 자리를 한칸씩 옮길 예정
        //원형버퍼이기 때문에 %로 writePos 계산할 예정
    
    // Detection (input side) and metering (output side), one per channel
    std::vector<TruePeakDetector> detectors;
        //Input True peak 측정
    std::vector<TruePeakDetector> meterDetectors;
        //Output True peak 측정
    
    //위의 각 detector 의 내부에는 이전 샘플을 보관하는 history와 현재위치를 나타내는 pos 가 있음 (객체가 들어있는 벡터)
    
    //Gain-path state
    float releaseState = 1.0f;  //위 주석설명에서의 r[n-1]. 바로 이전의 샘플 지점
                                //이전 시점에 계산한 release gain
    SlidingMinimum slidingMin;
        //위의 SlidingMinimum 이라는 클래스가 미리 선언되어있기때문에 여기서 객체 만들 수 있는것
    
    std::vector<float> averageBuffer; // last(lookahead+1) values of m[n]
    int averagePos = 0;
    double averageSum = 0.0;
    
    /* 전체흐름
     releaseState : Release가 적용된 현재 gain, r[n]
     => slidingMin.process() : 최근 구간의 최솟값 m[n] 계산
     => averageBuffer : 최근 m[n] 값들을 저장
        //최근 계산한 게인값들이 저장됨 (averageBuffer 에)
     
       ** windowSize = lookaheadSamples + 1 이기 때문에
        lookaheadrk 2 라면 2+1 개의 최근 m[n] 값을 저장함
     
     => smoothedGain (저장된 값들의 평균. 실제 오디오에 적용한 gain)
     
     */
    
    std::atomic<float> currentGrDb { 0.0f };
    std::atomic<float> outputTruePeak { 0.0f };
    //atomic<float>으로 여러 스레드가 접근할때 원자적인 읽기/쓰기를 지원함
    
    
    
};

//plugin off 시 처리방법
//processBlockBypassed() or processBlock() 내부 바이패스 분기

//우선 여러 규격에 따른 레벨 측정값으로 변화시켜야 함
    
