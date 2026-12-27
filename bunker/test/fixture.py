"""Generate encrypted test-only master tables from the server schema."""
import functools,re,sys,subprocess,msgpack
from pathlib import Path
src=Path('internal/masterdata/entities.go').read_text()
@functools.lru_cache(None)
def schema_for(name):
    schema=re.search('type EntityM'+name+r' struct \{\n(.*?)\n\}',src,re.S)[1]
    return tuple(tuple(l.split()[:2]) for l in schema.splitlines() if l.strip() and not l.strip().startswith(('_','//')))
def row(name,**values):
    result=[]
    for field,t in schema_for(name):
        result.append(values.pop(field,dict(bool=False,string='').get(t,0)))
    assert not values,values
    return result
tables={name:[] for f in Path('internal').rglob('*.go') for name in re.findall(r'"(m_[a-z0-9_]+)"',f.read_text())}
tables.update(m_config=[row('Config',ConfigKey='CONSUMABLE_ITEM_ID_FOR_GOLD',Value='51')],
 m_main_quest_route=[row('MainQuestRoute',MainQuestRouteId=i,MainQuestSeasonId=1+(i>1)+(i>3),SortOrder=i) for i in [1,2,3,4]],
 m_quest_scene_choice=[row('QuestSceneChoice',MainFlowQuestSceneId=2,QuestFlowType=1,ChoiceNumber=i,QuestSceneChoiceEffectId=i+100) for i in [1,2]],
 m_quest_scene_choice_effect=[row('QuestSceneChoiceEffect',QuestSceneChoiceEffectId=i+100,QuestSceneChoiceGroupingId=55) for i in [1,2]],
 m_gimmick=[row('Gimmick',GimmickId=123,GimmickType=8)],
 m_gimmick_interval=[row('GimmickInterval',GimmickId=123,MaxValue=3,IntervalValue=30)],
 m_side_story_quest_scene=[row('SideStoryQuestScene',SideStoryQuestId=2,SideStoryQuestSceneId=i+3,SortOrder=i) for i in range(1,8)],
 m_side_story_quest_limit_content=[row('SideStoryQuestLimitContent',SideStoryQuestLimitContentId=2,EventQuestChapterId=1,DifficultyType=1)],
 m_event_quest_sequence_group=[row('EventQuestSequenceGroup',EventQuestSequenceGroupId=1,EventQuestSequenceId=1,DifficultyType=1)],
 m_event_quest_sequence=[row('EventQuestSequence',EventQuestSequenceId=1,SortOrder=1,QuestId=4)],
 m_shop_item=[row('ShopItem',ShopItemId=8,PriceType=2,Price=5)],
 m_shop_item_content_possession=[row('ShopItemContentPossession',ShopItemId=8,PossessionType=6,PossessionId=23,Count=2,SortOrder=1)],
 m_pvp_season=[row('PvpSeason',PvpSeasonId=7,SeasonStartDatetime=1600000000000,SeasonEndDatetime=4070908800000,PvpGradeGroupId=5)],
 m_explore=[row('Explore',ExploreId=3,ConsumeItemCount=1,RewardLotteryCount=0)],
 m_cage_ornament=[row('CageOrnament',CageOrnamentId=16,CageOrnamentRewardId=1,EndDatetime=253402300799000)],
 m_cage_ornament_reward=[row('CageOrnamentReward',CageOrnamentRewardId=1,PossessionType=12,Count=5)],
 m_quest_scene=[row('QuestScene',QuestSceneId=i,QuestId=i//2,SortOrder=i,IsMainFlowQuestTarget=True) for i in range(2,10)],
 m_quest=[row('Quest',QuestId=i,IsCountedAsQuest=True,QuestFirstClearRewardGroupId=i) for i in range(1,5)],
 m_quest_first_clear_reward_group=[row('QuestFirstClearRewardGroup',QuestFirstClearRewardGroupId=i,PossessionType=12,Count=10*i,QuestFirstClearRewardType=1) for i in range(1,5)],
 m_user_quest_scene_grant_possession=[row('UserQuestSceneGrantPossession',QuestSceneId=2,PossessionType=2,PossessionId=77,Count=1)],
 m_gimmick_sequence_schedule=[row('GimmickSequenceSchedule',GimmickSequenceScheduleId=7,FirstGimmickSequenceId=11,EndDatetime=253402300799000)])
# Optional pressure test. Keep IDs used by the replay unchanged and add
# isolated entries separated from normal main-story scene progression.
if '--dense' in sys.argv:
    for i in range(1000,17000):
        tables['m_quest'].append(row('Quest',QuestId=i,QuestFirstClearRewardGroupId=i))
        for j in range(4):
            tables['m_quest_scene'].append(row('QuestScene',QuestSceneId=i*4+j,QuestId=i,SortOrder=j+1))
        tables['m_quest_first_clear_reward_group'].append(row('QuestFirstClearRewardGroup',
            QuestFirstClearRewardGroupId=i,PossessionType=12,Count=1,QuestFirstClearRewardType=1))
index={};payload=bytearray()
for name,rows in sorted(tables.items()):
    blob=msgpack.packb(rows)
    index[name]=[len(payload),len(blob)]
    payload.extend(blob)
out=subprocess.check_output(['openssl','enc','-aes-128-cbc','-K','36436230313332314545356536624265','-iv','45666341656634434165356536446141'],input=msgpack.packb(index)+payload)
Path(sys.argv[1]).write_bytes(out)
print(len(index),'tables')
