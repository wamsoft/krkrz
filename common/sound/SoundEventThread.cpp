
#include "tjsCommHead.h"

#include <algorithm>
#include "SoundEventThread.h"
#include "QueueSoundBufferImpl.h"
#include "TickCount.h"
#include "Random.h"
#include "UserEvent.h"

//---------------------------------------------------------------------------
tTVPSoundEventThread::tTVPSoundEventThread( tTVPSoundBuffers* parent )
	: tTVPThread("SoundEventThread"),
#ifdef __WINVER__
	EventQueue(this,&tTVPSoundEventThread::UtilWndProc),
#endif
	Buffers( parent ),
	SuspendThread( false ), PendingLabelEventExists( false ),
	NextLabelEventTick( 0 ), LastFilledTick( 0 ), WndProcToBeCalled( false )
{
#ifdef __WINVER__
	EventQueue.Allocate();
#else
	Application->addEventHandler(this);
#endif
	SetPriority(ttpHighest);
	StartThread();
}
//---------------------------------------------------------------------------
tTVPSoundEventThread::~tTVPSoundEventThread()
{
	SetPriority(ttpNormal);
	Terminate();
	ResetSuspend();
	Event.Set();
	WaitFor();
#ifdef __WINVER__
	EventQueue.Deallocate();
#else
	Application->removeEventHandler(this);
#endif
}
//---------------------------------------------------------------------------
// wake メッセージを受けたときの本体処理 (メインスレッド)。
void tTVPSoundEventThread::HandleWake()
{
	// pending events occur
	tTJSCriticalSectionHolder holder(Buffers->GetCriticalSection()); // protect the object

	WndProcToBeCalled = false;

	tjs_int64 tick = TVPGetTickCount();

	int nearest_next = TVP_TIMEOFS_INVALID_VALUE;

	for( auto i = Buffers->Begin(); i != Buffers->End(); i++)
	{
		int next = (*i)->FireLabelEventsAndGetNearestLabelEventStep(tick);
			// fire label events and get nearest label event step
		if(next != TVP_TIMEOFS_INVALID_VALUE)
		{
			if(nearest_next == TVP_TIMEOFS_INVALID_VALUE || nearest_next > next)
				nearest_next = next;
		}
	}

	tTJSCriticalSectionHolder tickholder(LabelTickCS);
	if(nearest_next != TVP_TIMEOFS_INVALID_VALUE)
	{
		PendingLabelEventExists = true;
		NextLabelEventTick = TVPGetRoughTickCount32() + nearest_next;
	}
	else
	{
		PendingLabelEventExists = false;
	}
}
//---------------------------------------------------------------------------
#ifdef __WINVER__
void tTVPSoundEventThread::UtilWndProc( NativeEvent& ev )
{
	// Window procedure of UtilWindow
	if( ev.Message == TVP_EV_WAVE_SND_BUF_THREAD && !GetTerminated())
		HandleWake();
	else
		EventQueue.HandlerDefault(ev);
}
#else
bool tTVPSoundEventThread::Dispatch( tjs_int message, tjs_int64 /*wparam*/, tjs_int64 /*lparam*/ )
{
	if( message == TVP_EV_WAVE_SND_BUF_THREAD && !GetTerminated() ) {
		HandleWake();
		return true;
	}
	return false;
}
#endif
//---------------------------------------------------------------------------
void tTVPSoundEventThread::ReschedulePendingLabelEvent(tjs_int tick)
{
	if(tick == TVP_TIMEOFS_INVALID_VALUE) return; // no need to reschedule
	tjs_uint32 eventtick = TVPGetRoughTickCount32() + tick;

	// 各 QueueSoundBuffer の BufferCS を持ったまま呼ばれる (PushPlaySample / StartPlay)。
	// ここで Buffers の CS を取ると、Execute (Buffers CS → 各 Update の BufferCS) と
	// 取る順が逆になりデッドロックする。予約時刻は専用の末端ロックだけで守る。
	tTJSCriticalSectionHolder holder(LabelTickCS);

	if(PendingLabelEventExists)
	{
		if((tjs_int32)NextLabelEventTick - (tjs_int32)eventtick > 0)
			NextLabelEventTick = eventtick;
	}
	else
	{
		PendingLabelEventExists = true;
		NextLabelEventTick = eventtick;
	}
}
//---------------------------------------------------------------------------
#define TVP_WSB_THREAD_SLEEP_TIME 60
void tTVPSoundEventThread::Execute(void)
{
	while(!GetTerminated())
	{
		// thread loop for playing thread
		tjs_uint32 time = TVPGetRoughTickCount32();
		TVPPushEnvironNoise(&time, sizeof(time));

		{	// thread-protected
			tTJSCriticalSectionHolder holder(Buffers->GetCriticalSection());

			// check PendingLabelEventExists
			bool pending;
			{
				tTJSCriticalSectionHolder tickholder(LabelTickCS);
				pending = PendingLabelEventExists;
			}
			if(pending)
			{
				if(!WndProcToBeCalled)
				{
					WndProcToBeCalled = true;
#ifdef __WINVER__
					EventQueue.PostEvent( NativeEvent(TVP_EV_WAVE_SND_BUF_THREAD) );
#else
					Application->SendAppEvent( TVP_EV_WAVE_SND_BUF_THREAD, 0, 0 );
#endif
				}
			}

			if(time - LastFilledTick >= TVP_WSB_THREAD_SLEEP_TIME)
			{
				for(auto i = Buffers->Begin(); i != Buffers->End(); i++)
				{
					if((*i)->ThreadCallbackEnabled)
						(*i)->Update();
				}
				LastFilledTick = time;
			}
		}	// end-of-thread-protected

		tjs_uint32 time2;
		time2 = TVPGetRoughTickCount32();
		time = time2 - time;

		if(time < TVP_WSB_THREAD_SLEEP_TIME)
		{
			tjs_int sleep_time = TVP_WSB_THREAD_SLEEP_TIME - time;
			bool pending;
			tjs_uint nexttick;
			{
				tTJSCriticalSectionHolder tickholder(LabelTickCS);
				pending = PendingLabelEventExists;
				nexttick = NextLabelEventTick;
			}
			if(pending)
			{
				tjs_int step_to_next = (tjs_int32)nexttick - (tjs_int32)time2;
				if(step_to_next < sleep_time)
					sleep_time = step_to_next;
				if(sleep_time < 1) sleep_time = 1;
			}
			Event.WaitFor(sleep_time);
		}
		else
		{
			Event.WaitFor(1);
		}
		if( !GetTerminated() ) {
			bool suspendrequest = false;
			{
				std::lock_guard<std::mutex> lock( SuspendMutex );
				suspendrequest = SuspendThread;
			}
			if( suspendrequest ) {
				Event.WaitFor( 0 );	// infinity
				ResetSuspend();
			}
		}
	}
}
//---------------------------------------------------------------------------
void tTVPSoundEventThread::Start()
{
	Event.Set();
}
//---------------------------------------------------------------------------
void tTVPSoundEventThread::CheckBufferSleep()
{
	tTJSCriticalSectionHolder holder(Buffers->GetCriticalSection());
	tjs_uint size, nonwork_count;
	nonwork_count = 0;
	size = (tjs_uint)Buffers->Size();
	for(auto i = Buffers->Begin(); i != Buffers->End(); i++)
	{
		if(!(*i)->ThreadCallbackEnabled)
			nonwork_count ++;
	}
	if(nonwork_count == size)
	{
		SetSuspend(); // all buffers are sleeping...
		// TVPStopPrimaryBuffer();
	}
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------

void tTVPSoundBuffers::ReleaseBuffers(bool disableevent) {
	tTJSCriticalSectionHolder holder(BufferCS);
	for( auto i = Buffers.begin(); i != Buffers.end(); ++i ) {
		(*i)->ReleaseSoundBuffer(disableevent);
	}
}
//---------------------------------------------------------------------------
void tTVPSoundBuffers::Shutdown() {
	if( EventThread )
		delete EventThread, EventThread = nullptr;
	ReleaseBuffers();
}
//---------------------------------------------------------------------------
void tTVPSoundBuffers::EnsureBufferWorking() {
	if( EventThread == nullptr ) {
		EventThread = new tTVPSoundEventThread(this);
#ifdef KRKRZ_CPU_CORE_AUDIO
		EventThread->SetProcessorNo(KRKRZ_CPU_CORE_AUDIO);
#endif
	}
	EventThread->Start();
}
//---------------------------------------------------------------------------
void tTVPSoundBuffers::CheckAllSleep() {
	if( EventThread ) EventThread->CheckBufferSleep();
}
//---------------------------------------------------------------------------
void tTVPSoundBuffers::AddBuffer( tTJSNI_QueueSoundBuffer * buffer ) {
	tTJSCriticalSectionHolder holder(BufferCS);
	Buffers.push_back(buffer);
}
//---------------------------------------------------------------------------
void tTVPSoundBuffers::RemoveBuffer( tTJSNI_QueueSoundBuffer * buffer) {
	bool bufferempty;
	{
		tTJSCriticalSectionHolder holder(BufferCS);
		auto i = std::find(Buffers.begin(), Buffers.end(), buffer);
		if(i != Buffers.end())
			Buffers.erase(i);
		bufferempty = Buffers.size() == 0;
	}
	if(bufferempty) {
		if(EventThread)
			delete EventThread, EventThread = nullptr;
	}
}
//---------------------------------------------------------------------------
void tTVPSoundBuffers::ReschedulePendingLabelEvent(tjs_int tick) {
	if(EventThread)
		EventThread->ReschedulePendingLabelEvent(tick);
}
//---------------------------------------------------------------------------
void tTVPSoundBuffers::ResetVolumeToAllSoundBuffer() {
	// call each SoundBuffer's SetVolumeToSoundBuffer
	tTJSCriticalSectionHolder holder(BufferCS);
	for( auto i = Buffers.begin(); i != Buffers.end(); i++) {
		(*i)->SetVolumeToStream();
	}
}
//---------------------------------------------------------------------------

