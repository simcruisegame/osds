# Builds data/tracks/tracks.json, the race tracks of the pause menu.
#
#   uv run --no-project --with shapely python scripts/tracks/curate.py <cache dir>
#
# The curated part is the list below: each track's name, place, kind, published length
# and published banking. Track operator specifications replace catalogue estimates where available. Everything
# about where a track is comes from OpenStreetMap (highway=raceway ways, ODbL), fetched once
# into the cache directory through Overpass:
#   - the loop: the outer boundary of every raceway line of the track (an oval's infield road
#     course, pit lanes, kart and dirt tracks left out by name), simplified to 1.5 m;
#   - the start: the point of the loop nearest the middle of the pit lane (the start/finish
#     straight of almost every US circuit); an oval with no pit lane mapped starts mid-way
#     along the straight that bows most (a D-oval's frontstretch);
#   - the bearing: ovals run counter-clockwise; road courses the way their mapped oneway runs;
#   - a road course's course: the same outer boundary (pit lanes left out), for the turn helpers and race cars;
#     where that is not the course (it leaves an oval, or a longer layout runs inside), ROUTES names the points
#     it passes and the line is routed through the raceway ways between them, the way they run.
# --courses writes only the ROUTES courses into the tracks.json there is (the loops stay; a moved start needs
# scripts/tracks/surface_key.py --rekey, or a new bake of data/tracks/surfaces.json).
# The mapped loop length is written beside the published one so a stale map shows.
import heapq, json, math, os, re, sys, time
from shapely.geometry import LineString, Point, Polygon
from shapely.ops import linemerge, polygonize, unary_union

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import overpass  # noqa: E402

WIKI = 'https://en.wikipedia.org/wiki/'
PRIMARY_SOURCES = {
    'daytona': ['https://www.daytonainternationalspeedway.com/wp-content/uploads/sites/1003/2021/03/05/2020_DIS_Media_Guide.pdf'],
    'talladega': ['https://www.talladegasuperspeedway.com/track-facts/', 'https://www.arcaracing.com/2022/04/19/talladega-superspeedway-track-profile/'],
}
# Published racing-surface widths, with aprons and pit roads excluded.
PUBLISHED_WIDTH_M = {'daytona': 40 * 0.3048, 'talladega': 48 * 0.3048}
# id, name (never shown, see named()), place, kind, published miles, banking deg (turns, frontstretch, backstretch), Wikipedia title, note, (lat, lon) to search
TRACKS = [
    ('daytona', 'Daytona International Speedway', 'Daytona Beach, Florida', 'oval', 2.5, (31, 18, 3), 'Daytona_International_Speedway', 'Turns 31°, tri-oval 18°, back straightaway 3°', (29.1852, -81.0705)),
    ('talladega', 'Talladega Superspeedway', 'Lincoln, Alabama', 'oval', 2.66, (33, 16.5, 2), 'Talladega_Superspeedway', 'Turns 33°, tri-oval 16.5°, straights 2°', (33.5670, -86.0650)),
    ('richmond', 'Richmond Raceway', 'Richmond, Virginia', 'oval', 0.75, (14, 8, 2), 'Richmond_Raceway', 'Turns 14°, frontstretch 8°, backstretch 2°', (37.5920, -77.4196)),
    ('bristol', 'Bristol Motor Speedway', 'Bristol, Tennessee', 'oval', 0.533, (26, 6, 6), 'Bristol_Motor_Speedway', 'Turns 24° at the bottom to 28° at the top, straights 4° to 8° (progressive)', (36.5157, -82.2570)),
    ('martinsville', 'Martinsville Speedway', 'Ridgeway, Virginia', 'oval', 0.526, (12, 0, 0), 'Martinsville_Speedway', 'Turns 12°, straights 0°', (36.6340, -79.8510)),
    ('charlotte', 'Charlotte Motor Speedway', 'Concord, North Carolina', 'oval', 1.5, (24, 5, 5), 'Charlotte_Motor_Speedway', 'Turns 24°, straights 5°', (35.3520, -80.6830)),
    ('darlington', 'Darlington Raceway', 'Darlington, South Carolina', 'oval', 1.366, (24, 6, 6), 'Darlington_Raceway', 'Turns 1-2 25°, turns 3-4 23° (24° used), straights 6°', (34.2955, -79.9055)),
    ('indianapolis', 'Indianapolis Motor Speedway', 'Speedway, Indiana', 'oval', 2.5, (9.2, 0, 0), 'Indianapolis_Motor_Speedway', 'Turns 9.2°, straights 0°', (39.7950, -86.2348)),
    # "Front" is by BANK_AT here, not by the line: 3 deg on the straight beside the pit lane's middle, 9 deg on the
    # dogleg straight (Jayski 2023 via Wikipedia; USGS 3DEP lidar AZ_MaricopaPinal_2020: 2.8 and 10-11 deg).
    ('phoenix', 'Phoenix Raceway', 'Avondale, Arizona', 'oval', 1.022, (10, 3, 9), 'Phoenix_Raceway', 'Turns 1-2 9°, turns 3-4 11° (10° used), the dogleg straight 9°, the other straight 3°; the line is where it has been since 2018, before the dogleg', (33.3747, -112.3115)),
    ('lasvegas', 'Las Vegas Motor Speedway', 'Las Vegas, Nevada', 'oval', 1.5, (20, 9, 9), 'Las_Vegas_Motor_Speedway', 'Turns 20°, straights 9°', (36.2720, -115.0110)),
    ('texas', 'Texas Motor Speedway', 'Fort Worth, Texas', 'oval', 1.5, (22, 5, 5), 'Texas_Motor_Speedway', 'Turns 1-2 20°, turns 3-4 24° (22° used), straights 5°', (33.0372, -97.2810)),
    ('kansas', 'Kansas Speedway', 'Kansas City, Kansas', 'oval', 1.5, (18.5, 10, 5), 'Kansas_Speedway', 'Turns 17° at the bottom to 20° at the top (progressive), frontstretch 10°, backstretch 5°', (39.1157, -94.8310)),
    ('michigan', 'Michigan International Speedway', 'Brooklyn, Michigan', 'oval', 2.0, (18, 12, 5), 'Michigan_International_Speedway', 'Turns 18°, frontstretch 12°, backstretch 5°', (42.0660, -84.2410)),
    ('pocono', 'Pocono Raceway', 'Long Pond, Pennsylvania', 'oval', 2.5, (9, 0, 0), 'Pocono_Raceway', 'Turn 1 14°, turn 2 8°, turn 3 6° (9° used for all three)', (41.0550, -75.5110)),
    ('dover', 'Dover Motor Speedway', 'Dover, Delaware', 'oval', 1.0, (24, 9, 9), 'Dover_Motor_Speedway', 'Turns 24°, straights 9°', (39.1900, -75.5300)),
    ('nashville', 'Nashville Superspeedway', 'Lebanon, Tennessee', 'oval', 1.33, (14, 9, 6), 'Nashville_Superspeedway', 'Turns 14°, frontstretch 9°, backstretch 6°', (36.0450, -86.4120)),
    ('atlanta', 'Atlanta Motor Speedway', 'Hampton, Georgia', 'oval', 1.54, (28, 5, 5), 'Atlanta_Motor_Speedway', 'Turns 28°, straights 5° (since the 2022 rebuild)', (33.3840, -84.3170)),
    ('homestead', 'Homestead-Miami Speedway', 'Homestead, Florida', 'oval', 1.5, (19, 4, 4), 'Homestead%E2%80%93Miami_Speedway', 'Turns 18° at the bottom to 20° at the top (progressive), straights 4°', (25.4520, -80.4090)),
    ('chicagoland', 'Chicagoland Speedway', 'Joliet, Illinois', 'oval', 1.52, (18, 11, 5), 'Chicagoland_Speedway', 'Turns 18°, frontstretch 11°, backstretch 5°', (41.4750, -88.0570)),
    ('iowa', 'Iowa Speedway', 'Newton, Iowa', 'oval', 0.875, (13, 10, 4), 'Iowa_Speedway', 'Turns 12° at the bottom to 14° at the top (progressive), frontstretch 10°, backstretch 4°', (41.6780, -93.0140)),
    ('gateway', 'Gateway Motorsports Park', 'Madison, Illinois', 'oval', 1.25, (10, 3, 3), 'Gateway_Motorsports_Park', 'Turns 1-2 11°, turns 3-4 9° (10° used); straights not published (3° assumed)', (38.6505, -90.1360)),
    ('newhampshire', 'New Hampshire Motor Speedway', 'Loudon, New Hampshire', 'oval', 1.058, (4.5, 1, 1), 'New_Hampshire_Motor_Speedway', 'Turns 2° at the bottom to 7° at the top (progressive), straights 1°', (43.3625, -71.4605)),
    ('watkinsglen', 'Watkins Glen International', 'Watkins Glen, New York', 'road', 3.45, None, 'Watkins_Glen_International', 'Full course with the Boot', (42.3369, -76.9272)),
    ('sonoma', 'Sonoma Raceway', 'Sonoma, California', 'road', 2.52, None, 'Sonoma_Raceway', 'Full course with the Carousel (the 1.99 mi short course leaves it out)', (38.1610, -122.4550)),
    ('cota', 'Circuit of the Americas', 'Austin, Texas', 'road', 3.426, None, 'Circuit_of_the_Americas', 'Grand Prix circuit, counter-clockwise', (30.1340, -97.6360)),
    ('roadamerica', 'Road America', 'Elkhart Lake, Wisconsin', 'road', 4.048, None, 'Road_America', '', (43.7980, -87.9960)),
    ('charlotteroval', 'Charlotte Motor Speedway Roval', 'Concord, North Carolina', 'road', 2.32, (24, 5, 5), 'Charlotte_Motor_Speedway', 'The 2024 layout. Oval turns 24°, oval straights 5°, infield flat; starts on the oval frontstretch', (35.3520, -80.6830)),
    ('indianapolisrc', 'Indianapolis Motor Speedway road course', 'Speedway, Indiana', 'road', 2.439, (9.2, 0, 0), 'Indianapolis_Motor_Speedway', 'The main straight and turn 1 of the oval, then the infield; oval turns 9.2°, infield flat', (39.7950, -86.2348)),
    ('lagunaseca', 'Laguna Seca Raceway', 'Monterey, California', 'road', 2.238, None, 'Laguna_Seca', 'Counter-clockwise, the Corkscrew', (36.5840, -121.7530)),
    ('roadatlanta', 'Road Atlanta', 'Braselton, Georgia', 'road', 2.54, None, 'Road_Atlanta', '', (34.1470, -83.8150)),
    ('sebring', 'Sebring International Raceway', 'Sebring, Florida', 'road', 3.741, None, 'Sebring_International_Raceway', 'Old airfield concrete in places', (27.4560, -81.3480)),
    ('limerock', 'Lime Rock Park', 'Lakeville, Connecticut', 'road', 1.53, None, 'Lime_Rock_Park', '', (41.9280, -73.3820)),
    ('vir', 'Virginia International Raceway', 'Alton, Virginia', 'road', 3.27, None, 'Virginia_International_Raceway', 'Full course', (36.5680, -79.2060)),
    ('midohio', 'Mid-Ohio Sports Car Course', 'Lexington, Ohio', 'road', 2.258, None, 'Mid-Ohio_Sports_Car_Course', '', (40.6890, -82.6360)),
    ('barber', 'Barber Motorsports Park', 'Birmingham, Alabama', 'road', 2.38, None, 'Barber_Motorsports_Park', '', (33.5320, -86.6190)),
]
# A street circuit: public streets, so no loop and no banking; the start is a point on its front straight.
STREETS = [
    dict(id='longbeach', name='Long Beach street circuit', place='Long Beach, California', kind='street', length_mi=1.968,
         start=[33.76255, -118.19305], bearing=None, centre=[33.7634, -118.1935], width_m=0, street='East Shoreline Drive',
         sources=['OpenStreetMap streets (ODbL)', WIKI + 'Grand_Prix_of_Long_Beach'], note='Public streets as they are on a normal day: no barriers'),
]
# The game and the docs call a track by its city and state only (owner, 2026-12-22): never by a venue, sponsor or nick name.
# The names in TRACKS and STREETS, and these others the map or a player may use, are kept to search by and to
# recognise in map data. They are NEVER SHOWN.
OTHER_NAMES = {
    'talladega': ['Alabama International Motor Speedway'],
    'richmond': ['Richmond International Raceway'],
    'bristol': ['Bristol International Speedway', 'Bristol International Raceway'],
    'charlotte': ["Lowe's Motor Speedway"],
    'indianapolis': ['Indy Motor Speedway'],
    'phoenix': ['Phoenix International Raceway', 'ISM Raceway'],
    'pocono': ['Pocono International Raceway'],
    'dover': ['Dover International Speedway', 'Dover Downs International Speedway'],
    'atlanta': ['EchoPark Speedway', 'Atlanta International Raceway'],
    'gateway': ['World Wide Technology Raceway', 'WWT Raceway', 'Gateway International Raceway'],
    'newhampshire': ['New Hampshire International Speedway'],
    'watkinsglen': ['Watkins Glen International Raceway'],
    'sonoma': ['Sears Point Raceway', 'Infineon Raceway'],
    'charlotteroval': ['Charlotte Roval', 'Charlotte Motor Speedway road course'],
    'indianapolisrc': ['Indianapolis road course', 'Indianapolis Motor Speedway grand prix course'],
    'lagunaseca': ['WeatherTech Raceway Laguna Seca', 'Mazda Raceway Laguna Seca', 'WeatherTech Raceway', 'Mazda Raceway'],
    'roadatlanta': ['Michelin Raceway Road Atlanta', 'Michelin Raceway'],
    'limerock': ['Lime Rock Raceway'],
    'longbeach': ['Long Beach Grand Prix', 'Grand Prix of Long Beach'],
}
# Short words a player may type; too short to recognise a track by in map data (many are towns). NEVER SHOWN either.
SEARCH_WORDS = {
    'talladega': ['Talladega'],
    'indianapolis': ['Indy', 'The Brickyard', 'Brickyard'],
    'newhampshire': ['Loudon', 'NHMS'],
    'watkinsglen': ['The Glen'],
    'sonoma': ['Sears Point'],
    'cota': ['COTA'],
    'charlotteroval': ['Roval'],
    'lagunaseca': ['Laguna Seca', 'Laguna'],
    'vir': ['VIR'],
}


def named(e, name):
    """The shown name: the city and state, with the plainest difference where two tracks share one place."""
    places = [t[2] for t in TRACKS] + [t['place'] for t in STREETS]
    shared = places.count(e['place']) > 1
    out = dict(id=e['id'], name=e['place'] + ((' (oval)' if e['kind'] == 'oval' else ' (road course)') if shared else ''), place=e['place'],
               never_shown_names=[name] + OTHER_NAMES.get(e['id'], []), never_shown_search=SEARCH_WORDS.get(e['id'], []))
    return {**out, **{k: v for k, v in e.items() if k not in out}}


# Raceway lines that are not an oval's own racing surface (matched per ';'-separated name part).
NOT_OVAL = re.compile(r"road course|roval|chicane|pit|flat track|dirt|kart|small oval|1/4|1/3|1/5|half mile|bullring|legends|lil'|drag|horseshoe|le mans|route 66|thunder valley|grand prix|warmup|escape|corner|allison|exotics|the strip|access|ten tenths", re.I)
# Concrete racing surfaces (each track's Wikipedia infobox): Bristol since 1992, Dover since 1995, Nashville
# Superspeedway (its ways in OpenStreetMap say surface=concrete too).
CONCRETE = {'bristol', 'dover', 'nashville'}
# Racing surface and last repave year of each track (OsdsSurfaces: track age, concrete grip). Repave years: Daily
# Downforce, "Every NASCAR race track's last repave" (https://dailydownforce.com/?p=16255) unless the note says
# otherwise; concrete: NBC Sports 2022, "The concrete facts about Nashville Superspeedway". None: not known.
DD = 'Daily Downforce, every NASCAR track\'s last repave (https://dailydownforce.com/?p=16255)'
NBC = 'NBC Sports 2022, the concrete facts about Nashville Superspeedway'
SURFACES = {
    'daytona': ('asphalt', 2011, [DD], '2011 full, 2012 partial'),
    'talladega': ('asphalt', 2006, [DD], None),
    'richmond': ('asphalt', 2004, [DD], None),
    'bristol': ('concrete', 2007, [NBC, DD], 'concrete since 1992; 2007 full, 2012 partial'),
    'martinsville': ('mixed', 2004, [NBC, DD], 'concrete turns since 1976, asphalt straights'),
    'charlotte': ('asphalt', 2006, [DD], None),
    'darlington': ('asphalt', 2008, [DD], '2008 full, 2021 partial'),
    'indianapolis': ('asphalt', 2004, [DD], None),
    'phoenix': ('asphalt', 2011, [DD], None),
    'lasvegas': ('asphalt', 2007, [DD], None),
    'texas': ('asphalt', 2017, [DD], None),
    'kansas': ('asphalt', 2012, [DD], None),
    'michigan': ('asphalt', 2012, [DD], None),
    'pocono': ('asphalt', 2012, [DD], None),
    'dover': ('concrete', 1995, [NBC, DD], 'concrete since 1995'),
    'nashville': ('concrete', 2001, [NBC], 'concrete from new, 2001; never repaved'),
    'atlanta': ('asphalt', 2022, [DD], 'repaved and reprofiled'),
    'homestead': ('asphalt', 2003, [DD], None),
    'chicagoland': ('asphalt', None, [DD], 'repave year not in the source'),
    'iowa': ('asphalt', 2006, [DD], 'never repaved: the original 2006 surface'),
    'gateway': ('asphalt', 2017, [DD], None),
    'newhampshire': ('asphalt', 2005, [DD], None),
    'watkinsglen': ('asphalt', 2016, [DD], None),
    'sonoma': ('asphalt', 2024, [DD], None),
    'cota': ('asphalt', 2022, [DD], '2022, partial 2024'),
    'roadamerica': ('asphalt', 2022, ['IMSA 2022-11-17, paving the future (https://www.imsa.com/news/2022/11/17/paving-the-future-with-an-eye-on-the-past/)'], 'first since 1995'),
    'charlotteroval': ('asphalt', 2006, [DD], 'the oval\'s 2006 repave; the infield (estimate)'),
    'indianapolisrc': ('asphalt', 2004, [DD], 'the oval\'s 2004 repave; the infield not known'),
    'lagunaseca': ('asphalt', 2023, ['Racer 2023-06-14, Laguna Seca completes repaving project'], 'first full since 2006'),
    'roadatlanta': ('asphalt', None, ['IMSA 2024-05-06, when old becomes new'], 'within the last decade; year not known'),
    'sebring': ('mixed', None, ['Wikiwand, Sebring International Raceway', 'OpenStreetMap highway=raceway surface=concrete (ODbL)'],
                'asphalt and 1940s concrete runway slabs; the concrete where OpenStreetMap tags it'),
    'limerock': ('asphalt', None, [], 'repave year not known'),
    'vir': ('asphalt', 2014, ['Racer 2014-08-15, VIR repaving'], 'first since 1999'),
    'midohio': ('asphalt', None, [], 'repave year not known'),
    'barber': ('asphalt', None, [], 'repave year not known'),
    'longbeach': ('asphalt', None, [], 'public streets: city pavement (OpenStreetMap surface=* where tagged)'),
}


def concrete_sections(ways):
    """The raceway ways OpenStreetMap tags surface=concrete, as [[lat, lon], ...] lines (pit lanes left out)."""
    out = []
    for w in ways:
        t = w.get('tags', {})
        if t.get('surface') == 'concrete' and not re.search('pit', t.get('name', ''), re.I):
            out.append([[round(p['lat'], 6), round(p['lon'], 6)] for p in w.get('geometry', ())])
    return [line for line in out if len(line) >= 2]


# The tracks where NASCAR enforces the line at the bottom of the banking, and the line's colour there.
BOUNDS_LINE = {'daytona': 'yellow', 'talladega': 'yellow', 'atlanta': 'white'}
BOUNDS_SOURCE = "Yahoo Sports, What Is NASCAR's Double Yellow Line Rule? Explained"


def put_surface(e, ways=None):
    """A track's surface, last repave year and their sources (SURFACES), and a mixed track's concrete parts."""
    surface, year, sources, note = SURFACES[e['id']]
    e['surface'] = surface
    e['repave_year'] = year
    e['surface_sources'] = sources
    if note:
        e['surface_note'] = note
    e.pop('concrete', None)
    if surface == 'mixed':
        e['concrete'] = {'turns': e['id'] == 'martinsville'}
        if ways is not None:
            sections = concrete_sections(ways)
            if sections:
                e['concrete']['sections'] = sections

# Progressive banking, [bottom, top] in degrees (the mean stays the TRACKS figure): (turns, straights or None).
# "Progressive" banking rises from the bottom lane to the top lane.
PROGRESSIVE = {
    # Wikipedia, Bristol Motor Speedway, citing Jayski "Statistical Advance: Analyzing the Food City 500" (2024-03-13):
    # turns 24 to 28 deg, straights 4 deg at the bottom to 8 deg at the top.
    'bristol': ([24, 28], [4, 8]),
    # Wikipedia, Kansas Speedway, citing ESPN/Jayski "Kansas Speedway" (2018-10-21): 17 deg bottom lane, 20 deg top lane.
    'kansas': ([17, 20], None),
    # Wikipedia, Homestead-Miami Speedway, citing ESPN/Jayski (2018-11-19): progressive 18-20 deg.
    'homestead': ([18, 20], None),
    # Wikipedia, Iowa Speedway, citing IndyCar "The Setup: Iowa" (2023-07-18): progressive 12 to 14 deg.
    'iowa': ([12, 14], None),
    # Wikipedia, New Hampshire Motor Speedway, citing Jayski (2024-06-18): progressive 2-7 deg.
    'newhampshire': ([2, 7], None),
}

OVERPASS = overpass.ENDPOINT
# Courses the outer boundary cannot give: the OpenStreetMap nodes the lap passes, in driving order, from just
# before the start line. Between two nodes the shortest way round is taken, so each place with a choice needs a
# node on the right branch. Checked against what the maps call the layout and against the published length.
ROUTES = {
    # The 2024 layout: the infield's long straight to the hairpin that climbs onto the oval ("Roval 2024" in
    # OpenStreetMap), then both chicanes (a node in the middle of each, or the route stays on the oval).
    'charlotteroval': [4040734683, 9668619993, 1310156421, 1310156332, 5598633093, 4066108101, 8526490848, 8526490853, 8526490857,
                       6331852926, 6331852931, 6331852936],
    # The same ways as OpenStreetMap's circuit relation 20573734: the square corner after the long infield
    # straight (5622912432), not the older curve, and no motorcycle corners.
    'indianapolisrc': [9166624174, 1369753350, 1369736688, 3009478477, 3009478476, 1369736707, 5622912432, 1653878785],
    # The same ways as OpenStreetMap's circuit relation 20390457: the Carousel (316916560) and the
    # corner after it (316916619, not the short cuts by the drag strip), the outside line of
    # turn 7 (316916635), the turn 9 chicane (4954001534) and the far hairpin (316916923).
    'sonoma': [316916929, 316916528, 316916560, 316916619, 316916632, 316916635, 1309519366, 4954001534, 316917004, 316916917, 316916923],
}
# Where a routed lap starts when the middle of the pit lane is not on its line: a node, and metres on from it.
ROUTE_STARTS = {
    'indianapolisrc': (9166624174, 0.0),   # OpenStreetMap's mapped start/finish line (way 1213055867)
    'charlotteroval': (6331852936, 80.0),  # on the frontstretch after the chicane, which lies beside the pit lane's middle (80 m: estimate)
}


# An oval's start/finish line where the middle of its mapped pit lane is not beside it: (lat, lon) on the line.
# "Estimate" is said where no source gives the exact place.
OVAL_STARTS = {
    # The middle of the tri-oval, where the surveyed bank_profile starts (nascar.com 2022-04-21: the line is centred in it).
    'daytona': (29.187873, -81.072634),
    # The middle of the curved 11 deg frontstretch (lidar IL_19County_2024: 10.4-11.0 deg); the mapped pit
    # lane's middle projected onto the 5 deg backstretch (lidar 4.7-5.1 deg).
    'chicagoland': (41.473004, -88.059789),
    # The middle of the straight on the drag strip's side: the speedway's maps draw the line there
    # (bristolmotorspeedway.com/documents/bms_facility_map.pdf, .../bristol-speedway-seating.pdf). The mapped pit
    # lane is a ring round the whole lap, so its "middle" was a point in a turn.
    'bristol': (36.516022, -82.256202),
    # The middle of the bowed front, before the middle of the main grandstand, as the speedway's seating map draws
    # it (lvms.com/documents/lvms-speedway-seating-chart.pdf); the pit lane is mapped in three pieces.
    'lasvegas': (36.27449, -115.01263),
    # The flat between the two kinks of the front (charlottemotorspeedway.com/documents/cms-seating-chart-2020.pdf).
    'charlotte': (35.352292, -80.68558),
    # The same (texasmotorspeedway.com/documents/tms-luxury-suites-map.pdf); the pit lane's middle is at the first kink.
    'texas': (33.037225, -97.284273),
    # About 1,250 ft past the tri-oval's middle toward turn 1 (nascar.com 2022-04-21, start-finish line placement;
    # speedwaydigest.com article 53102).
    'talladega': (33.563102, -86.069095),
    # Between the old turn 2 and the dogleg since 2018 (nascar.com 2018-03-08; nbcsports.com, "just before the
    # track's dog leg"); the middle of that straight is an estimate.
    'phoenix': (33.372915, -112.312243),
    # The mapped start/finish line (OpenStreetMap way 1213055867).
    'indianapolis': (39.793157, -86.238862),
    # Before the building in the middle of the stands, which the speedway says is right behind the line
    # (iowaspeedway.com/maps; the building: OpenStreetMap way 422540527).
    'iowa': (41.673768, -93.01477),
    # On the straight with the pit lane, before the main stand's middle (darlingtonraceway.com/maps: before Tyler
    # Tower and the Wallace stand; OpenStreetMap ways 161202224, 161270381). The metre along it is an estimate.
    'darlington': (34.293661, -79.906098),
}
# Where bank_front_deg holds, on tracks whose line is not in the middle of that straight and whose straights
# differ: the game reads the front and back figures a quarter lap either side of this point (OsdsTracks::MakeFrame),
# or of the line where there is none.
BANK_AT = {
    'talladega': (33.566075, -86.071111),
    'phoenix': (33.375431, -112.313258),
    'iowa': (41.672708, -93.013177),
}
# Ovals whose front is a bend at the line itself (Wikipedia, List of NASCAR tracks: tri-ovals and D-shaped ovals).
# Every other oval's line lies on a straight piece: a plain oval, the flat of a quad-oval (Charlotte, Texas,
# Atlanta), past Talladega's tri-oval, before Phoenix's dogleg.
CURVED_FRONT = {'daytona', 'richmond', 'lasvegas', 'kansas', 'michigan', 'nashville', 'chicagoland', 'iowa'}


def bend_at(loop, lat, lon, reach_m):
    """Degrees a closed (lat, lon) loop turns between reach_m before and after a point, and the most it turns anywhere."""
    kx, ky = 111320 * math.cos(math.radians(lat)), 110540
    ring = LineString([((b - lon) * kx, (a - lat) * ky) for a, b in loop + loop[:1]])

    def bend(s):
        p, q, r = (ring.interpolate((s + d) % ring.length) for d in (-reach_m, 0, reach_m))
        turn = math.atan2(r.y - q.y, r.x - q.x) - math.atan2(q.y - p.y, q.x - p.x)
        return abs(math.degrees((turn + math.pi) % (2 * math.pi) - math.pi))
    return bend(ring.project(Point(0, 0))), max(bend(s) for s in range(0, int(ring.length), 10))


def line_fault(t):
    """Why a track's start/finish line cannot be where it is, or None (the limits are estimates)."""
    if t['kind'] == 'oval' and t['id'] not in CURVED_FRONT:
        bend, _ = bend_at(t['loop'], *t['start'], 50.0)
        return f"{t['id']}: the lap turns {bend:.0f} deg at the line; the real line is on a straight" if bend > 1.5 else None
    bend, most = bend_at(t.get('course') or t['loop'], *t['start'], 100.0)
    return f"{t['id']}: the line is in a turn ({bend:.0f} deg; the tightest turns {most:.0f})" if bend > 0.6 * most else None


def fetch(cache, key, lat, lon):
    """The raceway ways within 2.5 km, with their nodes."""
    place_kx, dy = 111320 * math.cos(math.radians(lat)), 2500 / 110540
    dx = 2500 / place_kx
    q = f'[out:json][timeout:100][bbox:{lat - dy:.5f},{lon - dx:.5f},{lat + dy:.5f},{lon + dx:.5f}];way[highway=raceway];out geom;'
    found = overpass.ask(q, os.path.join(cache, key + '-ways.json'))['elements']
    return [w for w in found if any(math.hypot((p['lon'] - lon) * place_kx, (p['lat'] - lat) * 110540) <= 2500 for p in w.get('geometry', ()))]


def route(elements, via):
    """The closed lap through the via nodes along the raceway ways, never against a one-way: [(lat, lon)], the
    first point not repeated. Raises ValueError when the map does not hold the route (never bridge a gap)."""
    edges, at = {}, {}
    for w in elements:
        t, nodes, pts = w.get('tags', {}), w.get('nodes', ()), w.get('geometry', ())
        for n, p in zip(nodes, pts):
            at[n] = (p['lat'], p['lon'])
        for a, b in zip(nodes, nodes[1:]):
            d = math.hypot((at[a][1] - at[b][1]) * 111320 * math.cos(math.radians(at[a][0])), (at[a][0] - at[b][0]) * 110540)
            if t.get('oneway') != '-1':
                edges.setdefault(a, []).append((b, d))
            if t.get('oneway') not in ('yes', '1'):
                edges.setdefault(b, []).append((a, d))
    lap = []
    for a, b in zip(via, via[1:] + via[:1]):
        best, back, queue = {a: 0.0}, {}, [(0.0, a)]
        while queue:
            d, n = heapq.heappop(queue)
            if n == b:
                break
            if d > best[n]:
                continue
            for m, step in edges.get(n, ()):
                if d + step < best.get(m, math.inf):
                    best[m], back[m] = d + step, n
                    heapq.heappush(queue, (d + step, m))
        if b not in back:
            raise ValueError(f'no raceway from node {a} to node {b}')
        leg, n = [], b
        while n != a:
            leg.append(n)
            n = back[n]
        lap += leg[::-1]
    if len(set(lap)) != len(lap):
        raise ValueError('the route passes a point twice: a via node is on the wrong branch')
    return [at[n] for n in lap]


def routed(elements, via, start, start_at=None):
    """A routed course as tracks.json holds it: the line from the start, its length, the bearing there. The start is the
    point of the line nearest the given one, or start_at: (node, metres on from it)."""
    lap = route(elements, via)
    if start_at:
        node = next(p for w in elements for n, p in zip(w['nodes'], w['geometry']) if n == start_at[0])
        start = (node['lat'], node['lon'])
    kx, ky = 111320 * math.cos(math.radians(start[0])), 110540
    pts = [((lon - start[1]) * kx, (lat - start[0]) * ky) for lat, lon in lap]
    ring = LineString(pts + pts[:1])
    # Simplify from the start point, so that the line begins and ends there.
    s = (ring.project(Point(0, 0)) + (start_at[1] if start_at else 0.0)) % ring.length
    ahead = [(ring.project(Point(p)), p) for p in pts]
    first = ring.interpolate(s)
    line = LineString([first] + [p for d, p in ahead if d > s + 0.5] + [p for d, p in ahead if d < s - 0.5] + [first]).simplify(1.5)
    a, b = ring.interpolate((s - 15) % ring.length), ring.interpolate((s + 15) % ring.length)
    ll = [[round(start[0] + y / ky, 6), round(start[1] + x / kx, 6)] for x, y in line.coords]
    return dict(course=ll, mapped_mi=round(line.length / 1609.344, 3), bearing=round(math.degrees(math.atan2(b.x - a.x, b.y - a.y)) % 360, 1),
                start=ll[0])


def width_m(kind, miles, tid):
    if tid in PUBLISHED_WIDTH_M:
        return PUBLISHED_WIDTH_M[tid]
    # OpenStreetMap rarely maps a raceway's width and the vector tiles drop it: typical widths
    # by kind (superspeedways about 18 m, intermediate ovals 16 m, short ovals 15 m, road courses 13 m).
    if kind == 'oval':
        return 18.0 if miles >= 2.4 and tid not in ('indianapolis', 'pocono') else 16.0 if miles >= 1.0 else 15.0
    return 13.0


def analyse(elements, lat0, lon0, oval, start_at=None):
    kx, ky = 111320 * math.cos(math.radians(lat0)), 110540
    ll = lambda x, y: [round(lat0 + y / ky, 6), round(lon0 + x / kx, 6)]
    ways = []
    for w in elements:
        if 'geometry' not in w:
            continue
        t = w.get('tags', {})
        ways.append(dict(name=t.get('name', ''), ow=t.get('oneway', ''),
                         g=LineString([((p['lon'] - lon0) * kx, (p['lat'] - lat0) * ky) for p in w['geometry']])))
    if oval:
        use = [w for w in ways if not (w['name'] and all(NOT_OVAL.search(p) for p in w['name'].split(';')))]
    else:
        use = [w for w in ways if 'pit' not in w['name'].lower()]
    u = unary_union(list(polygonize(unary_union([w['g'] for w in use]))))
    big = max([u] if u.geom_type == 'Polygon' else list(u.geoms), key=lambda p: p.area)
    ring = Polygon(big.exterior).simplify(1.5)
    if not ring.exterior.is_ccw:
        ring = Polygon(list(ring.exterior.coords)[::-1])
    ext = ring.exterior
    pits = [w for w in ways if re.search(r'pit (lane|road)', w['name'], re.I) and not re.search(r'exit|entry|warmup|road course|roval|formula|1/4', w['name'], re.I)]
    pits = pits or [w for w in ways if 'pit' in w['name'].lower()]
    # A pit lane mapped in pieces is one lane; one that rings the whole lap (Bristol) has no middle to go by.
    lanes = linemerge([w['g'] for w in pits]) if pits else None
    lanes = [g for g in getattr(lanes, 'geoms', [lanes]) if not g.is_ring] if pits else []
    if start_at:
        s = ext.project(Point((start_at[1] - lon0) * kx, (start_at[0] - lat0) * ky))
    elif lanes:
        s = ext.project(max(lanes, key=lambda g: g.length).interpolate(0.5, normalized=True))
    else:
        n, L = 400, ext.length
        pts = [ext.interpolate(L * i / n) for i in range(n)]
        hd = [math.atan2(pts[(i + 1) % n].y - pts[i].y, pts[(i + 1) % n].x - pts[i].x) for i in range(n)]
        straight = [abs((hd[(i + 5) % n] - hd[i - 5] + math.pi) % (2 * math.pi) - math.pi) < 0.12 for i in range(n)]
        first = straight.index(False)
        runs, cur = [], []
        for j in [(first + k) % n for k in range(n)]:
            if straight[j]:
                cur.append(j)
            elif cur:
                runs.append(cur); cur = []
        if cur:
            runs.append(cur)
        bow = lambda r: max(LineString([pts[r[0]], pts[r[-1]]]).distance(pts[j]) for j in r)
        r = max(sorted(runs, key=len, reverse=True)[:2], key=bow)
        s = L * r[len(r) // 2] / n
    q = ext.interpolate(s)
    a, b = ext.interpolate((s - 15) % ext.length), ext.interpolate((s + 15) % ext.length)
    dx, dy = b.x - a.x, b.y - a.y  # counter-clockwise along the loop
    if not oval:
        near = min([w for w in ways if 'pit' not in w['name'].lower()], key=lambda w: w['g'].distance(q))
        t = near['g'].project(q)
        g1, g2 = near['g'].interpolate(max(0, t - 10)), near['g'].interpolate(min(near['g'].length, t + 10))
        wdx, wdy = g2.x - g1.x, g2.y - g1.y
        if near['ow'] == '-1':
            wdx, wdy = -wdx, -wdy
        if near['ow'] in ('yes', '1', '-1') and wdx * dx + wdy * dy < 0:
            dx, dy = -dx, -dy
    c = big.centroid
    return dict(start=ll(q.x, q.y), bearing=round((math.degrees(math.atan2(dx, dy)) + 360) % 360, 1), centre=ll(c.x, c.y),
                mapped_mi=round(ext.length / 1609.344, 3), loop=[ll(x, y) for x, y in ext.coords])


def put_route(e, elements):
    """Gives a track its routed course; its length on the map is then the course's, not the oval's."""
    r = routed(elements, ROUTES[e['id']], e['start'], ROUTE_STARTS.get(e['id']))
    if e['id'] in ROUTE_STARTS:
        e['start'] = r['start']
    e.update(mapped_mi=r['mapped_mi'], bearing=r['bearing'], course=r['course'])
    print(f"{e['id']:15} routed {r['mapped_mi']:.3f} mi / {e['length_mi']} published ({(r['mapped_mi'] / e['length_mi'] - 1) * 100:+.1f} %), "
          f"start {e['start']}, bearing {r['bearing']}")


def write(path, doc):
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(doc, f, indent=1, ensure_ascii=False)
        f.write('\n')


def courses(path, cache):
    """--courses: the ROUTES courses into the tracks.json there is, and nothing else."""
    with open(path, encoding='utf-8') as f:
        doc = json.load(f)
    for tid, name, place, kind, miles, bank, wiki, note, (lat, lon) in TRACKS:
        if tid not in ROUTES:
            continue
        e = next(t for t in doc['tracks'] if t['id'] == tid)
        put_route(e, fetch(cache, {'charlotteroval': 'charlotte', 'indianapolisrc': 'indianapolis'}.get(tid, tid), lat, lon))
        e['note'] = note
        dated = 'OpenStreetMap course route (ODbL), fetched '
        e['sources'] = [s for s in e['sources'] if not s.startswith(dated)] + [dated + time.strftime('%Y-%m-%d')]
        e['sources'].insert(1, e['sources'].pop())
    write(path, doc)


def surfaces(path, cache):
    """--surfaces: the SURFACES table into the tracks.json there is, and nothing else (a mixed track's ways from the cache)."""
    with open(path, encoding='utf-8') as f:
        doc = json.load(f)
    for e in doc['tracks']:
        if e['id'] not in SURFACES:
            continue
        ways = None
        if SURFACES[e['id']][0] == 'mixed':
            lat, lon = e['centre']
            ways = fetch(cache, {'charlotteroval': 'charlotte', 'indianapolisrc': 'indianapolis'}.get(e['id'], e['id']), lat, lon)
        put_surface(e, ways)
    write(path, doc)
    print(path, 'surfaces of', len(doc['tracks']), 'tracks')


def main():
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    path = os.path.join(root, 'data', 'tracks', 'tracks.json')
    try:
        with open(path, encoding='utf-8') as existing:
            kept = json.load(existing)['tracks']
        previous = {t['id']: t for t in kept if 'bank_profile' in t}
        # A road course's measured cross-slope (scripts/tracks/bank_profile.py) stays while its course does.
        crossed = {t['id']: t for t in kept if 'cross_profile' in t}
    except FileNotFoundError:
        previous, crossed = {}, {}
    args = [a for a in sys.argv[1:] if a not in ('--courses', '--surfaces')]
    cache = args[0] if args else os.path.join(os.environ.get('TEMP', '/tmp'), 'osds-tracks')
    os.makedirs(cache, exist_ok=True)
    if '--courses' in sys.argv:
        return courses(path, cache)
    if '--surfaces' in sys.argv:
        return surfaces(path, cache)
    out = []
    for tid, name, place, kind, miles, bank, wiki, note, (lat, lon) in TRACKS:
        key = {'charlotteroval': 'charlotte', 'indianapolisrc': 'indianapolis'}.get(tid, tid)
        # A road course on an oval (the Roval, Indianapolis's) starts on the oval's frontstretch and
        # keeps the oval's banked loop where it runs on it.
        a = analyse(fetch(cache, key, lat, lon), lat, lon, oval=kind == 'oval' or key != tid, start_at=OVAL_STARTS.get(tid))
        e = dict(id=tid, name=name, place=place, kind=kind, length_mi=miles, mapped_mi=a['mapped_mi'], start=a['start'], bearing=a['bearing'],
                 centre=a['centre'], width_m=width_m(kind, miles, tid),
                 sources=['OpenStreetMap highway=raceway ways (ODbL), fetched ' + time.strftime('%Y-%m-%d'), WIKI + wiki], note=note)
        e['sources'][1:1] = PRIMARY_SOURCES.get(tid, [])
        put_surface(e, fetch(cache, key, lat, lon) if SURFACES[tid][0] == 'mixed' else None)
        if tid in BOUNDS_LINE:
            e['out_of_bounds_line'] = BOUNDS_LINE[tid]
            e['out_of_bounds_source'] = BOUNDS_SOURCE
        if bank:
            e.update(bank_turn_deg=bank[0], bank_front_deg=bank[1], bank_back_deg=bank[2], loop=a['loop'])
            if tid in BANK_AT:
                e['bank_at'] = list(BANK_AT[tid])
            turns, straights = PROGRESSIVE.get(tid, (None, None))
            if turns:
                e['bank_turn_range_deg'] = turns
            if straights:
                e['bank_straight_range_deg'] = straights
        if kind == 'road' and key == tid:
            # The course a road circuit's driver follows (the turn helpers' and the race cars' line): the
            # outer boundary of its raceway lines, pit lanes left out, as the oval's loop.
            e['course'] = a['loop']
        if tid in ROUTES:
            put_route(e, fetch(cache, key, lat, lon))
        if tid in previous:
            old = previous[tid]
            if old['loop'] == a['loop'] and old['start'] == a['start']:
                e['bank_profile'] = old['bank_profile']
            else:
                print(f"{tid}: mapped loop or grid moved; resample the elevation profile for the new geometry")
        if tid not in ROUTES and line_fault(e):
            raise SystemExit(line_fault(e) + ': name the point in OVAL_STARTS')
        out.append(named(e, name))
        print(f"{tid:15} {a['mapped_mi']:6.3f} mi mapped / {miles} published, start {a['start']} bearing {a['bearing']}")
    for street in STREETS:
        put_surface(street)
    out += [named(street, street['name']) for street in STREETS]
    doc = dict(version=1, note='Race tracks of the pause menu (OsdsTracks), made by scripts/tracks/curate.py. A track is called by its city and state (name). never_shown_names and never_shown_search are only for the search box and for recognising the place in map data: never show them. Start points, bearings, centres and oval loops come from OpenStreetMap highway=raceway ways (ODbL). Published dimensions use the sources listed for each track. OSDS is not affiliated with or endorsed by any track or racing series.', tracks=out)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    for e in doc['tracks']:
        old = crossed.get(e['id'])
        if old and old.get('course') == e.get('course'):
            e['cross_profile'] = old['cross_profile']
        elif old:
            print(f"{e['id']}: course moved; rerun scripts/tracks/bank_survey.py and bank_profile.py for it")
    write(path, doc)
    print(path, len(out), 'tracks')


if __name__ == '__main__':
    main()
