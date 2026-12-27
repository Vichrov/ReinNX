"""Read-only preflight for Global 3.7.1 metadata. No binaries are copied or patched."""
import struct
import sys
from pathlib import Path

actor = 'Dark.Animation.ActorControllerWithGesturePan'
detector = 'Dark.Game.TurnBattle.TurnBattleGesturePanDetector'
camera = 'Dark.Animation.Camera.CameraAngleOffset'
pan = 'Adam.Framework.HumanInterfaceDevice.Gesture.GesturePanData'
hud = 'Dark.View.HeadUpDisplay.'
gesture = 'Adam.Framework.FrontEnd.UserInterface.EventSystemGestureDetector'
requirements = {
    'Dark.KernelGameplay': 'IsAutoPlaying:0 EnableAutoActorPlayer:0 DisableAutoActorPlayer:0',
    'Dark.KernelState':'get_SceneStatus:0',
    'Dark.StateMachine.SceneStatus':'get_CurrentSceneType:0',
    actor: 'GestureOnBegin:1 GestureOnRecognize:1 GestureOnEnd:1 IsPause:0',
    detector: 'GestureOnBegin:1 GestureOnRecognize:1 GestureOnEnd:1',
    camera: 'OnBeginEvent:1 OnRecognizingEvent:1 OnEndEvent:1',
    pan: '.ctor:0 set_Direction:1 set_PanLevel:1 set_ScreenPosition:1',
    'Adam.Framework.HumanInterfaceDevice.Gesture.GesturePan': 'GetPanLevel:1',
    'Adam.Framework.Core.Display': 'GetCentimetersToPixels:1',
    gesture: 'OnPointerDown:1 OnPointerUp:1 OnApplicationPause:1',
    'Dark.View.Title.TitleScreen': 'OnTapTitle:0',
    'Dark.View.UserInterface.Parts.DarkButton': 'OnTap:1 OnLongTap:1 OnEndLongTap:1 get_IsActive:0',
    'UnityEngine.EventSystems.EventSystem': 'get_current:0 RaycastAll:2',
    'UnityEngine.EventSystems.PointerEventData': '.ctor:1 set_pointerId:1 set_position:1',
    'UnityEngine.Object': 'FindObjectsOfType:1',
    'UnityEngine.Component': 'GetComponent:1',
    'UnityEngine.GameObject': 'GetComponent:1',
    'UnityEngine.Time': 'get_timeScale:0',
    'UnityEngine.RectTransformUtility': 'WorldToScreenPoint:2',
    hud+'BattleSystemMenuPresenter': '',
    hud+'Footer.FooterAction': '',
    hud+'Menu.AutoRunButtonAction': 'OnMoveStart:1',
    'Dark.Variable.HeadUpDisplay.Access.AccessIconParameter': 'get_AccessIconObjectId:0 get_OnDisableTouch:0',
    'Dark.View.UserInterface.OutGameAndroidBackKey': 'OnBackKeyClicked:0',
    'Dark.View.UserInterface.InGameAndroidBackKey': 'OnBackKeyClicked:0',
    'Cinemachine.CinemachineExtension':'get_VirtualCamera:0',
    'Cinemachine.CinemachineCore':'get_Instance:0 IsLive:1',
    'System.Type': '',
}
fields = {
    'UnityEngine.Object':'m_CachedPtr',
    actor: '_gesture', detector: '_gesturePan', camera: '_gesture',
    hud+'AccessIconAction': '_isVisible _currentAccessIconParameter _tapFieldCanvasGroup',
    'Dark.Variable.HeadUpDisplay.Access.AccessIconParameter': 'OnTap',
    hud+'Footer.FooterAction':'_isIn',
    hud+'BattleAutoView':'_autoButton',hud+'BattleMenuView':'_menuButton',
    hud+'BattleHighSpeedView':'_doubleSpeedButton',hud+'BattleCompanionSkillChangeView':'_skillButton',
    hud+'Menu.AutoRunButtonAction':'_autoRunButton _blockState',
    'UnityEngine.EventSystems.RaycastResult': 'm_GameObject',
}
def verify(path):
    data = Path(path).read_bytes()
    def read(at, fmt='I'):
        return struct.unpack_from('<'+fmt, data, at)[0]
    if read(0)!=0xFAB11BAF or read(4)!=24 or read(8)!=264:
        raise ValueError('Expected the supported IL2CPP v24 layout')
    def string(at):
        start = read(24)+read(at)
        return data[start:data.index(b'\0', start)].decode('utf8','replace')
    def table(index, size):
        start, length = struct.unpack_from('<II',data,8+8*index)
        if length%size or start+length>len(data):raise ValueError('invalid table')
        return range(start,start+length,size)
    types,methods,params,attrs = table(19,92),table(5,32),table(10,12),table(11,12)
    by_name={string(a+4)+'.'+string(a):a for a in types}
    errors=[]
    count=0
    for name in sorted(set(requirements)|set(fields)):
        if name not in by_name:
            errors.append(name);continue
        a=by_name[name]
        fs=[string(z) for z in attrs[read(a+36):read(a+36)+read(a+72,'H')]]
        for field in fields.get(name,'').split():
            if field not in fs:errors.append(name+' '+field)
            count+=1
        if name.endswith('.RaycastResult') and fs[0]!='m_GameObject':errors.append('RaycastResult layout')
        ms=methods[read(a+40):read(a+40)+read(a+68,'H')]
        for spec in requirements.get(name,'').split():
            matches=[m for m in ms if string(m)+':'+str(read(m+30,'H'))==spec]
            if len(matches)!=1:
                errors.append(name+' '+spec);continue
            if (name in (actor,detector,camera) and spec.endswith(':1')) or spec.startswith(('GetComponent:','FindObjectsOfType:')):
                desired='System.Type' if name.startswith('UnityEngine.') else pan
                if read(params[read(matches[0]+12)]+8)!=read(by_name[desired]+8):errors.append(name+' parameter '+spec)
            count+=1
    if errors:raise SystemExit('Mismatch: '+', '.join(errors))
    print('PASS', path, len(set(requirements)|set(fields)), 'types,',count,'methods and fields')
if __name__=='__main__':
    if len(sys.argv)<2: raise SystemExit('Supply global-metadata.dat path(s)')
    for arg in sys.argv[1:]:verify(arg)
