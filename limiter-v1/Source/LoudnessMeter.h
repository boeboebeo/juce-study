
/*
 LoudnessMeter.h
 
 ITU-R BS.1770.4 / EBU R128 loudness meter (header-only. no .cpp)
    // 이 헤더파일안에 클래스 선언 + 함수구현하겠다는 뜻
    //측정 알고리즘 자체는 ITU의 BS.1770, EBU R128은 그걸 방송에 적용한 권고
 
 Signal flow (per channel)
 
    **sub-block : 100ms 분량의 오디오 조각
 
    x ---> K-weighting filter (shelf -> high-pass) ---> y
      ---> y^2 accumulated over a 100 ms SUB-BLOCK (필터를 통과한 y 를 제곱해서 100ms 동안 누적)
      ---> per-channel mean square, weighted by G_c and summed over channels
          (각 채널마다 계산한 평균제곱 에너지에 가중치 G_c 를 곱한다음 합산
           일반적인 스테레오는 두 채널의 가중치가 각각 1 임)
      ---> energy of one sub-block: e[k]
          (여기서의 k 는 몇번째 100ms 구간인지 나타내는 인덱스)
 
    //그렇게 해서 만든 e[k]를 가지고 아래의 세가지 측정값을 만듦
    (M은 그 100ms 의 블럭 네개를 가지고 평균, S는 30개의 블럭을 가지고 평균)
 
    K-weighting -> 100ms energy e[k]
 
 Everything else is built from the sub-block energies e[k]:
 
    M : mean of the last 4 sub-blocks (400ms), no gating
    S : mean of the last 30 sub-blocks (3s), no gating
    I : every 100ms one 400ms ms gating block (mean of the last 4 sub-blocks,
        i.e. 75% overlap) is classified and stored in a histogram;
        the histogram is then gated twice (absolute -70LUFS, relative -10LU) to give the grogramme loudness
        // 0.4s 블록을 히스토그램에 쌓고 2단 게이팅
        //400ms 측정 창을 100ms 마다 갱신 -> 이전 측정 (4개의 subblock)과 겹치는 비율이 75%이다.
 
        //absolute Gate : -70LUFS 보다 조용한 블록 제외
        //Relative Gate : 전체음량을 기준으로 상대적으로 너무 조용한 블록 제외. 기준은 -10LU
 
    loudness = -0.691 + 10 * log10(energy)           [LUFS]
 
        //전력은 진폭의 제곱에 비례
        //energy E 가 평균 제곱에 기반한 에너지값이기 떄문에, 10 * log10을 사용
        //LUFS 는 K-weighting 을 거친 신호읲 평균 제곱 에너지를 기반으로 하므로 10log10 사용
 
    (-0.691 : BS.1770에서 사용하는 보정 상수. K-weighting filter 가 1kHz에서 올려주는 양을 상쇄.)
    (평균은 반드시 선형 영역에서 내야하기때문에, 마지막에 로그처리.
    이미 제곱된 양이기때문에 10log__ 계산식 사용. 20log__는 진폭(제곱전)값에 쓰는것)
 
    Real-time rules : prepare(), process() never does. The three results are published through std::atomic<float>, so the GUI thread can poll them without locks.
 
    //필요한 메모리를 미리 할당함. 여기서는 메모리를 새로 할당하지 않는 다는 뜻
    //실시간 오디오처리에서는 processBlcok() 에서 동적으로 메모리를 할당하면 처리 지연이나 오디오 끊김이 발생할수도 있음. process()는 절대 할당하지 않음 <- 48kHz 이고, 버퍼가 512 samples 라면 10.7ms 안에 무조건 끝내야 하고, 못 맞추면 소리가 끊김
        //그래서 할당은 재생전에 호스트가 부르는 prepare() 에서 한번만 하고, process()는 미리 만든 배열에 인덱스로만 접근
        //process() 의 할당은 힙 메모리를 동적으로 할당하는건데, 시간을 예측할 수 없으므로 피함
    //std::atomic<float> 은 GUI 와 오디오처리 스레드가 측정값을 안전하게 주고받기 위해 사용
 
 
    ** Integrated 는 시작부터 지금까지 모든 400ms 블록이 필요함
    근데, 그걸 배열에 계속 쌓으면 메모리가 한없이 늘고, audio 스레드에서 할당이 생김.
    또, 상대게이트는 먼저 평균을 구해 문턱을 정하고, 그 문턱 위만 다시 평균하는 두번의 패스가 필요하다.
 */

#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>


//=================================================================
//One biquad section, transposed direct form 2, double precision(float 대신 double 을 사용)
//the 38Hz high-pass has poles very close to z = 1, so float would lose accuracy
    //double 이 더 많은 유효자릿수를 제공하므로, 극점이 단위원에 가까운 필터를 계산할때 수치적인 안정성을 제공

struct LoudnessBiquad
    //struct : 사용자 정의 자료형 (LoudnessBiquad 라는 자료형을 직접 만드는 것)
    //LoudnessBiquad filter; <= 이렇게 객체를 생성할 수 있음
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        //b:입력신호 적용 계수, a:출력신호의 피드백에 적용되는 계수
    double z1 = 0.0, z2 = 0.0;
        //z:이전 계산의 일부를 저장해두는 중간 기억값 (입력, 출력 샘플 자체는 아님. 계산중간에 나온 값)
        //이전 샘플의 영향이 현재 계산에 얼마나 반영되어야 하는지를 담는 내부 상태 값
    
    inline double process (double x) noexcept
    //오디오 샘플 하나(x)를 입력받아 필터링 된 샘플 하나(y)를 반환하는 함수
    //y[n] = b0*x[n] + z1*[n]
    //[n] = 현재 시점(sample index)
    {
        const double y = b0 * x + z1; //현재 출력 계산
        
        z1 = b1 * x - a1 * y + z2;  //다음 샘플을 위한 첫번째 상태 계산
        //z1[n+1] = b1*x[n] - a1*y[n] + z2[n] <-현재시점에 가지고 있는 z2 상태값
        
        z2 = b2 * x - a2 * y;   //다음 샘플을 위한 두번째 상태 계산
        //z2[n+2] = b2*x[n] - a2y[n]
        
        //z1, z2 는 현재 샘플의 계산에 사용한 뒤 새로운 값으로 갱신됨
        return y;
    }
    
    //외부에서 double output = filter.process(input); <= 이렇게 사용할 수 있음
    
    void clear() noexcept { z1 = z2 = 0.0; }
    //필터 내부상태(이전 샘플 처리하면서 기억했던 값) 다시 초기화
};


//========================================================================
class LoudnessMeter
{
public:
    //Value shown for "no signal" (also the floor of every reading)
    static constexpr float silenceLufs = -120.0f;
    
    
    //Message thread / before playback.
    //Allocates and computes filter coefficients. <= 위 LUFS 의 k-weighting filter 의 두 단계의 필터 계수를 계산한다.
        //stage 1 : high-shelf filter
        //stage 2 : low cut filter
    
    //메모리 할당이나 초기준비작업은 prepare() 에서 처리해서 실시간 오디오 처리 이전에 수행함
    //실행 시간이 예측하기 어려운 작업들 포함
    void prepare (double sampleRate, int newNumChannels)
    {
        fs = sampleRate;
        numChannels = juce::jmax(1, newNumChannels);
        subBlockLength = juce::jmax(1, (int)std::lround(0.1 * fs)); //100ms
            //std::lround : 실수를 가장 가까운 정수로 반올림
        
        //아래 private 에 둘은 vector<double> 로 선언되어있음 (선언위치가 아래여도 상관x)
        //channels만 => std::vector<ChannelState> channels;
        channelWeights.assign ((size_t) numChannels, 1.0);
        channels.assign ((size_t) numChannels, ChannelState());
        subBlockSumSquares.assign ((size_t) numChannels, 0.0);
        
        for (auto& c : channels)    //=ChannelState& c : channels
        {
            makeKWeightingStage1 (fs, c.shelf);
            makeKWeightingStage2 (fs, c.highPass);
            
            //channelState 객체는 channels[0] : shelf , highPass, channels[1] : shelf, highPass 이렇게 각각 두개의 필터 객체(LoudnessBiquad 자료형의 변수)를 가지고 있음
            // c.shelf : c 라는 객체 안에 들어있는 shelf 라는 변수를 의미함
                // . : 해당 객체가 가지고 있는 멤버에 접근할때 사용하는 연산자 (여기서는 멤버변수에 접근함)
            // 아래의 makeKWeightingStage 함수에 LoudnessBiquad& f 라는 매개변수로 c.shelf 를 전달하는 것 (& : 복사하지 않고, 원본 객체를 참조함. 직접참조하므로, 그 자료형으로 만들어진 객체 내부의 값이 바뀜)
        }
        
        histogramEnergySum.assign ((size_t) histogramBins, 0.0);
        histogramCount.assign ((size_t) histogramBins, 0u);
        
        reset();
        
    }
    
    //per-chennel weight G_c of BS.1770 (L, R, C = 1.0; Ls, Rs = 1.41; LFE = 0)
    //surround channel(Rs, Ls) 에 더 높은 가중치를 적용하고, LFE 채널은 측정에서 제외
    //LUFS 측정시 특정 오디오 채널의 가중치를 설정하는 함수
    void setChannelWeight (int channel, double weight) noexcept
    {
        if (channel >= 0 && channel < (int) channelWeights.size())
            channelWeights[(size_t) channel] = weight;
        
        //setChannelWeight(1, 1.41); 이렇게 호출된다면, 1번채널의 가중치를 1.41로 변경하겠다는 뜻
        //아래의 if 문은 이게 1이상의 유효한 채널인지(음수가 아닌지)
        //그리고 실제 채널의 개수보다 작은 실제의 채널인지 파악하는 것
        //ex. setChannelWeight(2, 1.41); 입력시
            //=> channelWeights = {1.0, 1.0, 1.41, 1.0}; 이렇게 변경됨
    }
    
    //full-reset (prepare, or a host reset)
    //audio thread or while not processing
    void reset() noexcept
    {
        for (auto& c : channels)
        {
            c.shelf.clear();
            c.highPass.clear();
        }
        
        std::fill (subBlockSumSquares.begin(), subBlockSumSquares.end(), 0.0);
        samplesInSubBlock = 0;
        
        std::fill (energyRing.begin(), energyRing.end(), 0.0);
        ringPos = 0;
        
        clearIntegrated();
        cleanSubBlocks = 0;
        // the ring really is "silence before the start" nothing stale
        
        publish();
        
    }
    
    //Thread safe. the GUI (reset button) or  the processor(transport change) asks, the audio thread executes at the start of the next process() call.
    void requestIntegratedReset() noexcept { integratedResetRequested.store(true); }
        //process() 에서 if (integratedResetRequested.exchange (false)) 이렇게 호출할 예정
        //기존값이 true 였다면 조건문 실행됨
        //만약 GUI reset버튼이 직접 clearIntegrated()를 실행한다면 aduio thread 는 데이터 계산 + 동시에 message thread 는 같은 데이터를 초기화하려 함 => 동시에 수정/읽는 문제 생성 (Data Race)
            //그래서 std::atomic<bool> 사용으로 요청 플래그를 여러 스레드에서 안전하게 주고받음
    
    
    //audio thread . measures the buffer; does not modify it
    void process (const juce::AudioBuffer<float>& buffer) noexcept
        //DAW 에서 512 개 samples 짜리 스테레오 오디오버퍼를 전달했다면
            //L : channel 0 -> x[0], x[1] , ... x[511]
            //R : channel 1 -> x[0], x[1] , ... x[511] 이렇게 전달받음
        //const : 이 함수에서 원본 버퍼의 오디오데이터를 수정하지 않겠다는 의미
    {
        
        //초기화 완료되었는지 확인
        if (channels.empty()) //chanenls 이라는 컨테이너가 비어있는지 확인하는 함수
            return; //prepare() has not been called yet
            //return 을 만나면 process()함수 전체가 즉시 종료됨 (채널 데이터가 1개 이상 있다면)
        
        
        //Integrated Loudness 초기화 요청 확인
        if (integratedRequested.exchange(false)) //기존값이 true 라면 조건문 안으로 들어감 (false 라면 들어가지 않음) -> 플래그는 다시 false 로 바뀐다.
        {
            clearIntegrated();
            cleanSubBlocks = -1;
                //the sub-block that is running right now started before the reset
            //finishSubBlock() 확인
            publish();
                //publish() 이 함수안에 momentaryLufs.store(value); 이런 코드가 있다면 std::atomic<float> 에 현재 momentary LUFS 값을 저장하겠다는 뜻
                //GUI message Thread 가 그 값을 안전하게 읽어서 미터에 표시함
        }
        
        
        //처리할 채널수와 샘플수 확인
        const int activeChannels = juce::jmin(buffer.getNumChannels(), numChannels);
        const int numSamples = beffer.getNumSamples();
        int done = 0;
            //이번에 전달된 오디오 버퍼안에서 지금까지 처리한 샘플의 개수를 추적함
        
        
        //work in segments that end exactly on a sub-block boundary. so the block size chosen by the host never changes the result
        //오디오 버퍼를 서브 블록 경계에 맞춰 나누어 처리
        while (done < numSamples)
        {
            const int take = juce::jmin(numSamples - done, subBlockLength - samplesInSubBlock);
                //현재 버퍼의 크기와 서브블록의 크기 비교
    /*
     ex. 100ms 서브블록이라면 sr 48000 * 0.1 = 한 서브블록당 4800개의 샘플이 있음
     
        Buffer size (한번에 전달되는 샘플의 개수가 512 samples 라면
            512 * 10 = 5120
            서브블록 하나를 완성하기 위해서 여러개의 DAW 버퍼를 사용해야함
            (반대로 DAW 버퍼가 서브블록보다 클 수 도 있음)
     
        => 두 가지 남은 샘플 중 작은쪽만큼 처리하는 것
     */
            //take : 이번 반복에서 실제로 처리할 샘플 수
            
            for (int ch = 0; ch < activeChannels; ++ch)
            {
                auto& state = channels[(size_t) ch];
                    //해당 채널의 필터 상태를 가져오는 코드
                const float* in = buffer.getReadPointer (ch) + done;
                    //이번에 처리할 오디오 샘플의 시작 위치를 가리키는 포인터를 만듦
                    //ex. 현재 done = 100이라면 buffer.getReadPointer(0) + 100 -> Left 채널의 100번째 샘플을 가리키게 됨
                        //데이터가 있는 메모리 위치를 가리키는 포인터
                
                double sum = 0.0;
                for (int i = 0; i < take; ++i)
                {
                    const double y = state.highPass.process(
                                        state.shelf.process((double) in[i])
                                                            );
                    // 실제 K-weighting filter 처리와 에너지 계산하는 부분
                    //in[i] = in[0], in[1], in[2] .... , in[155] 까지의 총 156개의 샘플을 처리하게 되는것 (if take = 156이면)
                    //shelf filter 그리고 그 출력을 -> high-pass filter 에 입력시킴
                    
                    sum += y * y;
                    //y[n]^2 => 제곱해서 그값들을 다 더함 (양수에너지로 누적)
                }
                
                //A NaN/int in the input would stay in the filter memory forever.
                //check once per segment (cheap) instead of once per sample (샘플 하나하나가 아니라, take 구간의 제곱합을 검사함)
                if (! std::isfinite (sum))
                    // ! : 만약 sum 이 NaN 이나 Infinity 면 아래 코드 실행해라 (유한한 숫자가 아니면)
                {
                    state.shelf.clear();
                    state.highPass.clear();
                    sum = 0.0;  //비정상적인 값이 발생했으므로 해당 구간의 에너지 누적값을 0으로 처리
                }
                
                subBlockSumSquares[(size_t) ch] += sum;
                //방금의 그 누적합을 서브블록 누적 변수에 더함
                
            }
            
            samplesInSubBlock += take;
            done += take;
            //처리위치, 서브블록 진행 상태 업데이트
            
            if (samplesInSubBlock == subBlockLength) //서브블록 완성되었는지 확인
                finishSubBlock();   //완성되었다면 서브블록 마무리
        }
    }
    
    //Any thread
    float getMomentaryLufs() const noexcept { return momentaryLufs.load(); }
    float getShortTermLufs() const noexcept { return shortTermLufs.load(); }
    float getIntegratedLufs() const noexcept { return integratedLufs.load(); }
    
    
    //K-weighting coefficients for any sample rate
    //analog prototype + bilinear transform
    
    static void makeKWeightingStage1 (double sampleRate, LoudnessBiquad& f) noexcept
    {
        // Head-related high shelf: +4 dB above ~1.7 kHz.
        // 단순히 1.68kHz 를 기준으로 고음을 올리는게 아니고, 정해진 주파수 응답을 가진 필터를 수학적으로 구현한다는 것
        const double f0 = 1681.974450955533;    //아날로그 필터의 기준 주파수
        const double gainDb = 3.999843853973347;
        const double q = 0.7071752369554196;
        
        //일반적인 High-shelf 필터를 직접 설계하는거라면 f0 = 1681, gainDb = 4 처럼 간단하게 지정해도 되는데, 이 긴 소숫점음 ITU-R BS.1770 의 K-weighting filter 계수를 재현하기 위해서 정밀하게 지정한 값
        //하드코딩 (직접 숫자나 문자열 써넣는것) <- 외부에서 받아오거나, 어떤 값을 계산하는것이 아니고

        
        //아날로그 프로토타입 -> 디지털 계수로 변환하는 부분
        const double k = std::tan (kPi * f0 / sampleRate);
        const double vh = std::pow (10.0, gainDb / 20.0);
        const double vb = std::pow (vh, 0.4996667741545416);

        const double a0 = 1.0 + k / q + k * k;
        f.b0 = (vh + vb * k / q + k * k) / a0;
        f.b1 = 2.0 * (k * k - vh) / a0;
        f.b2 = (vh - vb * k / q + k * k) / a0;
        f.a1 = 2.0 * (k * k - 1.0) / a0;
        f.a2 = (1.0 - k / q + k * k) / a0;
    }
    
    
    static void makeKWeightingStage2 (double sampleRate, LoudnessBiquad& f) noexcept
    {
        // "RLB" high-pass, ~38 Hz.
        const double f0 = 38.13547087602444;
        const double q = 0.5003270373238773;

        const double k = std::tan (kPi * f0 / sampleRate);
        const double a0 = 1.0 + k / q + k * k;

        f.b0 = 1.0;
        f.b1 = -2.0;
        f.b2 = 1.0;
        f.a1 = 2.0 * (k * k - 1.0) / a0;
        f.a2 = (1.0 - k / q + k * k) / a0;
    }
    
    // energy -> LUFS, clamped to silenceLufs
    static float energyToLufs (double energy) noexcept
    {
        if (energy <= 0.0)
            return silenceLufs;
        
        return juce::jmax (silenceLufs, (float) (-0.691 + 10.0 * std::log10 (energy)));
        //위에 static constexpr float silenceLufs = -120.0f; 라고 정의해둠
    }
    
private:
    static constexpr double kPi = 3.14159265358979323846;
    
    static constexpr int momentarySubBlocks = 4;  //0.4s = 400ms
    static constexpr int shortTermSubBlocks = 30; //3s
    
    //Gating histogram : 0.01 LU bins from -70LUFS upward (the last bin also holds everything louder
        //구간 하나의 폭은 0.01LU
        //시작점은 -70LUFS
    // 9000 * 0.01 = 90LU 표현
        //-70부터 시작하니까 -70 + 90 = +20LUFS 까지의 범위 ( -70LUFS ~ +20LUFS )
    
    static constexpr double histogramFloorLufs = -70.0;
    static constexpr double histogramBinWidth = 0.01;
    static constexpr int histogramBins = 9000;
    
    struct ChannelState
    {
        LoudnessBiquad shelf, highPass;
    };
    
    
}
