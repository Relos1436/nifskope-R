#include "spellbook.h"

#include "gl/glshape.h"
#include "gl/gltools.h"
#include "glview.h"
#include "acplog.h"

#include <QElapsedTimer>
#include "nifskope.h"
#include "spells/blocks.h"

#include "lib/coacd.h"
#include "lib/nvtristripwrapper.h"
#include "lib/qhull.h"
#include "meshoptimizer/src/meshoptimizer.h"

#include <QBoxLayout>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QMap>
#include <QMessageBox>
#include <QCoreApplication>
#include <QLibrary>
#include <QProgressDialog>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QSpinBox>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <mutex>
#include <thread>

#ifdef Q_OS_WIN32
// Declared by hand rather than including windows.h, which drags several
// hundred macros into a file full of Qt and would rename things in it.
extern "C" {
	__declspec( dllimport ) int __stdcall CreatePipe( void **, void **, void *, unsigned long );
	__declspec( dllimport ) int __stdcall SetStdHandle( unsigned long, void * );
	__declspec( dllimport ) int __stdcall ReadFile( void *, void *, unsigned long, unsigned long *, void * );
}
#endif

//! ACP: CoACD's progress, read out of its log.
//!
//! The library is a DLL with three entry points -- run, free, set log level --
//! and no progress callback, no cancel and no way to ask how far along it is.
//! What it does have is a logger, and at "info" it narrates itself: the stage
//! it is in (`- Decomposition (MCTS)`, `- Merge Convex Hulls`, `- Preprocess`
//! when preprocessing is on), a percentage within the stage, the size of the
//! queue of parts still to decompose, and warnings -- including the one that
//! says it could not reach the convex hull limit it was given, which until now
//! was thrown away with the rest of the log.
//!
//! It writes that through spdlog's wincolor sink, which caches the console
//! HANDLE when the sink is constructed. Redirecting the CRT's stdout does
//! nothing to it -- measured, it breaks it -- so the standard output HANDLE is
//! replaced with a pipe BEFORE the library is first loaded, and left that way
//! for the life of the process. Nothing else in a GUI build writes there.
//!
//! The pipe must be drained for as long as the library is loaded: a full pipe
//! blocks its writer, and the writer is CoACD itself.
namespace AcdProgress
{
	static std::mutex	mtx;
	static QString	stage;			// last "- ..." line
	static QString	detail;			// last ordinary line
	static QStringList	warnings;	// anything above info, kept for the caller
	static void *	pipeRead = nullptr;

	static void reset()
	{
		std::lock_guard< std::mutex >	lock( mtx );
		stage.clear();
		detail.clear();
		warnings.clear();
	}

	static QString text()
	{
		std::lock_guard< std::mutex >	lock( mtx );
		if ( stage.isEmpty() && detail.isEmpty() )
			return QString();
		if ( detail.isEmpty() )
			return stage;
		if ( stage.isEmpty() )
			return detail;
		return stage + QLatin1StringView( " -- " ) + detail;
	}

	static QStringList takeWarnings()
	{
		std::lock_guard< std::mutex >	lock( mtx );
		QStringList	w = warnings;
		warnings.clear();
		return w;
	}

	static void addLine( const QString & line )
	{
		// [2026-11-28 23:13:23.433] [CoACD] [info]  - Merge Convex Hulls
		int	a = line.indexOf( QLatin1StringView( "[CoACD] [" ) );
		if ( a < 0 )
			return;
		a += 9;
		int	b = line.indexOf( QLatin1StringView( "] " ), a );
		if ( b < 0 )
			return;
		QString	level = line.mid( a, b - a );
		QString	msg = line.mid( b + 2 ).trimmed();
		if ( msg.isEmpty() )
			return;

		std::lock_guard< std::mutex >	lock( mtx );
		if ( msg.startsWith( QLatin1StringView( "- " ) ) ) {
			stage = msg.mid( 2 );
			detail.clear();
		} else if ( level != QLatin1StringView( "info" ) ) {
			if ( warnings.size() < 8 && !warnings.contains( msg ) )
				warnings.append( msg );
		} else {
			detail = msg;
		}
	}

#ifdef Q_OS_WIN32
	static void readerThread()
	{
		char	buf[4096];
		QByteArray	pending;
		for (;;) {
			unsigned long	n = 0;
			if ( !ReadFile( pipeRead, buf, (unsigned long) sizeof( buf ), &n, nullptr ) || n == 0 )
				return;
			pending.append( buf, qsizetype( n ) );
			for ( qsizetype nl = pending.indexOf( '\n' ); nl >= 0; nl = pending.indexOf( '\n' ) ) {
				addLine( QString::fromUtf8( pending.left( nl ) ).trimmed() );
				pending.remove( 0, nl + 1 );
			}
			if ( pending.size() > 65536 )		// a line that never ends
				pending.clear();
		}
	}

	//! Put the pipe in place. Must run before the CoACD library is loaded, and
	//! only ever does anything once.
	static bool begin()
	{
		struct SecAttrs { unsigned long len; void * sd; int inherit; };
		static const bool	ok = []() -> bool {
			void *	r = nullptr;
			void *	w = nullptr;
			SecAttrs	sa { (unsigned long) sizeof( SecAttrs ), nullptr, 1 };
			if ( !CreatePipe( &r, &w, &sa, 1u << 20 ) )
				return false;
			if ( !SetStdHandle( 0xFFFFFFF5u /* STD_OUTPUT_HANDLE */, w ) )
				return false;
			pipeRead = r;
			std::thread( readerThread ).detach();
			return true;
		}();
		return ok;
	}
#else
	static bool begin()
	{
		return false;
	}
#endif
}

// Brief description is deliberately not autolinked to class Spell
/*! \file havok.cpp
 * \brief Havok spells
 *
 * All classes here inherit from the Spell class.
 */

//! For Havok coordinate transforms
static const float havokConst = 7.0f;

//! Creates a convex hull using Qhull
class spCreateCVS final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Create Convex Shapes" ); }
	QString page() const override final { return Spell::tr( "Havok" ); }

	static bool hasGeometryData( const Node * node )
	{
		if ( !node )
			return false;
		if ( const Shape * s = dynamic_cast< const Shape * >( node ); s )
			return !( s->verts.isEmpty() || s->triangles.isEmpty() );
		const auto &	c = node->getChildren().list();
		for ( auto n : c ) {
			if ( hasGeometryData( n ) )
				return true;
		}
		return false;
	}

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		if ( !( nif && nif->getBSVersion() > 0 && index.isValid() ) )
			return false;
		if ( !nif->blockInherits( index, { "BSGeometry", "BSTriShape", "NiNode", "NiTriBasedGeom" } ) )
			return false;
		Scene * scene = nullptr;
		// ACP: hidden while a region is being painted.  In that mode the
		// whole-mesh hull is never the thing being asked for, and the two
		// entries sit next to each other with nearly the same name -- picking
		// the wrong one swallows the weapon in one slab and loses the
		// selection.  Create Convex Shape from Selection runs this spell
		// directly rather than through the menu, so hiding it costs nothing.
		if ( NifSkope * w = dynamic_cast< NifSkope * >( const_cast< NifModel * >( nif )->getWindow() ); w ) {
			if ( GLView * ogl = w->getGLView(); ogl )
				scene = ogl->getScene();
		}
		if ( !scene || !scene->renderer )
			return false;
		if ( scene->isSelModeRegion() )
			return false;
		QModelIndex iBlock = nif->getBlockIndex( index );
		if ( auto node = scene->getNode( nif, iBlock ); node )
			return hasGeometryData( node );
		return false;
	}

	struct MeshData {
		QVector<Vector3> verts;
		QVector<unsigned int> indices;
		void removeDuplicateVertices();
	};

	//! ACP: build from only these faces of one shape, instead of whole shapes.
	//!
	//! Set by Create Convex Shape from Selection.  It is a filter rather than
	//! a replacement mesh so that the geometry still comes from the one place
	//! that knows how to read it -- with the node transform applied and the
	//! Havok scale divided out -- and so that nothing has to hold a pointer
	//! to a Shape across this spell.  That pointer is not safe to hold: this
	//! spell edits the nif and opens dialogs, and a repaint during one of them
	//! rebuilds the scene and deletes every Shape in it.
	const QSet<quint32> *	acpFaceFilter = nullptr;
	int	acpFaceFilterShape = -1;

	static float getHavokScale( const NifModel * nif );
	static void getShapeData( QVector<MeshData> & meshes, NifModel * nif, const Node * node, int rootNode,
								const QSet<quint32> * faceFilter = nullptr, int faceFilterShape = -1 );
	static bool createConvexShapes( QVector<MeshData> & meshes, CoACD & coacd );
	static void addLabel( QBoxLayout * parent, const QString & l );
	static QDoubleSpinBox * addSpinBox( QBoxLayout * parent, const QString & l,
										double v, double minVal, double maxVal, int nDigits );
	static QSpinBox * addSpinBox( QBoxLayout * parent, const QString & l, int v, int minVal, int maxVal );
	static QCheckBox * addCheckBox( QBoxLayout * parent, const QString & l, bool v );
	static QComboBox * addComboBox( QBoxLayout * parent, const QString & l, int v, const QStringList & itemList );
	static bool settingsDialog( CoACD & coacd, float & precision, float & radius, float & simplifyMaxError,
								bool & replaceShape, bool & enableCoACD );
	
	// sort and remove duplicates from a QVector of Vector4
	QVector<Vector4> SortUnique( QVector<Vector4> input )
	{
		QMap<uint, Vector4> hashmap;
		QMap<Vector4, bool> vectormap;
		QVector<Vector4> result;
		for ( Vector4 v : input )
		{
			hashmap.insert( qHash( v ), v );
		}
		for ( auto i = hashmap.constBegin(); i != hashmap.constEnd(); i++ )
			vectormap.insert( i.value(), false );
		for ( auto i = vectormap.constBegin(); i != vectormap.constEnd(); i++ )
			result.append( i.key() );
		return result;
	}
	
	// sort and remove duplicates from a QVector of Vector4 in place
	void SortUniqueInPlace( QVector<Vector4> & vector )
	{
		QMap<uint, Vector4> hashmap;
		QMap<Vector4, bool> vectormap;
		for ( Vector4 v : vector )
		{
			hashmap.insert( qHash( v ), v );
		}
		for ( auto i = hashmap.constBegin(); i != hashmap.constEnd(); i++ )
			vectormap.insert( i.value(), false );
		vector.clear();
		for ( auto i = vectormap.constBegin(); i != vectormap.constEnd(); i++ )
			vector.append( i.key() );
	}
	
	// find the mean of a QVector of Vector4
	Vector4 mean( QVector<Vector4> vector )
	{
		int len = vector.size();
		float xsum = 0, ysum = 0, zsum = 0, wsum = 0;
		
		for ( int i = 0; i < len; i++ )
		{
			xsum += vector[i][0];
			ysum += vector[i][1];
			zsum += vector[i][2];
			wsum += vector[i][3];
		}
		
		float x = 0, y = 0, z = 0, w = 0;
		x = xsum / len;
		y = ysum / len;
		z = zsum / len;
		w = wsum / len;
		
		return Vector4(x,y,z,w);
	}
	
	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		QModelIndex	iBlock = nif->getBlockIndex( index );
		QModelIndex	iParent = iBlock;
		if ( !nif->blockInherits( iParent, "NiNode" ) ) {
			iParent = nif->getBlockIndex( nif->getParent( iBlock ) );
			if ( !( iParent.isValid() && nif->blockInherits( iParent, "NiNode" ) ) )
				return index;
		}
		QElapsedTimer	acpT;
		acpT.start();

		QVector<MeshData>	meshes;
		{
			Scene * scene = nullptr;
			if ( NifSkope * w = dynamic_cast< NifSkope * >( nif->getWindow() ); w ) {
				if ( GLView * ogl = w->getGLView(); ogl )
					scene = ogl->getScene();
			}
			if ( !scene || !scene->renderer )
				return index;
			if ( auto node = scene->getNode( nif, iBlock ); node )
				getShapeData( meshes, nif, node, nif->getBlockNumber( iParent ),
								acpFaceFilter, acpFaceFilterShape );
		}
		if ( meshes.isEmpty() )
			return index;
		meshes.first().removeDuplicateVertices();
		qint64	msGather = acpT.elapsed();
		qsizetype	inVerts = meshes.constFirst().verts.size();
		qsizetype	inTris = meshes.constFirst().indices.size() / 3;
		if ( meshes.constFirst().verts.isEmpty() || meshes.constFirst().indices.isEmpty() )
			return index;

		CoACD	coacd;
		float	precision = 0.25f;
		float	radius = 0.05f;
		float	simplifyMaxError = 0.0f;
		bool	replaceShape = false;
		bool	enableCoACD = false;
		if ( !settingsDialog( coacd, precision, radius, simplifyMaxError, replaceShape, enableCoACD ) )
			return index;

		acpT.restart();		// the dialog was the user's time, not the tool's

		if ( simplifyMaxError >= 0.00005f ) {
			auto &	m = meshes.first();
			QVector<unsigned int>	newIndices;
			newIndices.resize( m.indices.size() );
			size_t	n = meshopt_simplify( newIndices.data(), m.indices.constData(), size_t( m.indices.size() ),
											&( m.verts.constFirst()[0] ), size_t( m.verts.size() ), sizeof( Vector3 ),
											12, simplifyMaxError, meshopt_SimplifyLockBorder, nullptr );
			newIndices.resize( qsizetype( n ) );
			m.indices = newIndices;
			m.removeDuplicateVertices();
		}
		qint64	msSimplify = acpT.restart();

		if ( enableCoACD && !createConvexShapes( meshes, coacd ) )
			return index;			// cancelled; the file has not been touched
		qint64	msCoacd = acpT.restart();

		if ( meshes.size() > 1 )
			nif->setState( BaseModel::Processing );
		QModelIndex	rigidBody = index;
		qint64	msHull = 0, msShrink = 0;
		qsizetype	totalHullVerts = 0, totalHullNorms = 0;
		// For each shape: make a convex hull or box shape from it
		for ( const MeshData & m : meshes ) {
			QModelIndex	iCVS;
			qsizetype	cvsVertCount = 0;
			qsizetype	cvsNormCount = 0;
			if ( enableCoACD && coacd.apxMode == 1 && m.verts.size() == 8 ) {	// CoACD approximation mode = box
				FloatVector4	boundsMin = FloatVector4( m.verts.constFirst() );
				FloatVector4	boundsMax = boundsMin;
				for ( qsizetype i = 1; i < 8; i++ ) {
					FloatVector4	v = FloatVector4( m.verts.at( i ) );
					boundsMin.minValues( v );
					boundsMax.maxValues( v );
				}
				FloatVector4	boundsCenter( ( boundsMin + boundsMax ) * 0.5f );
				FloatVector4	boundsDims( ( boundsMax - boundsMin ) * 0.5f );
				iCVS = nif->insertNiBlock( "bhkBoxShape" );
				nif->set<Vector3>( iCVS, "Dimensions", Vector3( boundsDims ) );
				// radius is always 0.1?
				// TODO: Figure out if radius is not arbitrarily set in vanilla NIFs
				nif->set<float>( iCVS, "Radius", radius );
				{
					QModelIndex	i = nif->insertNiBlock( "bhkTransformShape" );
					nif->setLink( i, "Shape", nif->getBlockNumber( iCVS ) );
					iCVS = i;
				}
				nif->set<Matrix4>( iCVS, "Transform", Transform( Vector3( boundsCenter ), 1.0f ).toMatrix4() );

			} else {									// CoACD disabled or approximation mode = convex hull
				// to store results of initial convex hull
				QVector<Vector4> hullVerts, hullNorms;
				
				// for intermediate steps
				QVector<QVector<Vector4>> hullTris;
				QVector<Vector4> hullVertsShrunk, hullPlanes, hullPlanesShrunk;
				
				// to store final convex shape data
				QVector<Vector4> convex_verts, convex_norms;

				QElapsedTimer	acpStage;
				acpStage.start();
				compute_convex_hull( m.verts, hullVerts, hullNorms, precision / getHavokScale( nif ) );
				msHull += acpStage.restart();

				{
					QVector<Vector4> tri(3);
					for ( int i = 0; i < hullVerts.size() - 1; i += 3 )
					{
						tri[0] = hullVerts[i];
						tri[1] = hullVerts[i + 1];
						tri[2] = hullVerts[i + 2];
						hullTris.append( tri );
					}
				}
				
				SortUniqueInPlace( hullVerts );
				int hullVertsInitialCount = hullVerts.size();
				
				Vector3 center = Vector3( mean( hullVerts ) );

// this seems broken somehow
#if 0
				// hullNorms seem a bit off sometimes, so construct them ourselves
				for ( int i = 0; i < hullTris.size(); i++ )
				{
					Vector3 v01 = Vector3( hullTris[i][1] ) - Vector3( hullTris[i][0] );
					Vector3 v12 = Vector3( hullTris[i][2] ) - Vector3( hullTris[i][1] );
					Vector3 normal = Vector3::crossproduct( v01, v12 );
					normal.normalize();
					float d = Vector3::dotproduct( normal, Vector3( hullTris[i][0] ) );
					
					// check that the center is on the inside
					float h = Vector3::dotproduct( normal, center ) - d;
					if ( h > 0 )
					{
						normal = -normal;
						d = -d;
					}
					
					hullPlanes.append( Vector4( normal, d ) );
				}
#endif
				
				// flip magnitude for calculations
				for ( int i = 0; i < hullNorms.size(); i++ )
					hullPlanes.append( Vector4( Vector3( hullNorms[i] ), -hullNorms[i][3] ) );
				
				if ( radius != 0 )
				{
					// shift planes toward center by distance radius
					for ( int i = 0; i < hullTris.size(); i++ )
					{
						Vector3 normal = Vector3( hullPlanes[i] );
						float d = hullPlanes[i][3];
						float h = Vector3::dotproduct( normal, center ) - d;
						int hsign;
						if ( h < 0 )
							hsign = -1;
						else
							hsign = 1;
						
						float d_act = abs( h );
						float d_new;
						// if the distance from center to plane is zero (or -zero !) don't change it.
						// otherwise, check to make sure it isn't too close to center, and if it is,
						// move it 99% of the way there instead
						if ( d != 0 )
						{
							if ( d_act < radius )
								d_new = d + 0.99 * d_act * hsign;
							else
								d_new = d + radius * hsign;
							
							hullPlanesShrunk.append( Vector4( normal, d_new ) );
						}
						else
							hullPlanesShrunk.append( Vector4( normal, d ) );
					}
					// sort and remove duplicate normals
					SortUniqueInPlace( hullPlanesShrunk );
					
					// calculate new points of intersection from the shrunk planes
					for ( int i = 0; i < hullPlanesShrunk.size() - 2; i++ )
					{
						Vector4 P1 = hullPlanesShrunk[i];
						Vector3 N1 = Vector3( P1 );
						
						for ( int j = i + 1 ; j < hullPlanesShrunk.size() - 1; j++ )
						{
							Vector4 P2 = hullPlanesShrunk[j];
							Vector3 N2 = Vector3( P2 );
							
							// check for parallel planes
							Vector3 D = Vector3::crossproduct( N1, N2 ); // cross product of two normals is a normal orthogonal to the two
							float mag_D = Vector3::dotproduct( D, D ); // vector dot product of itself is its magnitude
							// zero means the planes are parallel
							// one means the planes are perpendicular
							// vector dot product of itself cannot be negative so don't bother to do abs()
							if ( mag_D < 0.000001 )
								continue;
							
							for ( int k = j + 1 ; k < hullPlanesShrunk.size(); k++ )
							{
								Vector4 P3 = hullPlanesShrunk[k];
								Vector3 N3 = Vector3( P3 );
								
								// check for parallel planes
								Vector3 D1 = Vector3::crossproduct( N1, N3 );
								Vector3 D2 = Vector3::crossproduct( N2, N3 );
								float mag_D1 = Vector3::dotproduct( D1, D1 );
								float mag_D2 = Vector3::dotproduct( D2, D2 );
								if ( ( mag_D1 < 0.000001 ) || ( mag_D2 < 0.000001 ) )
									continue;
								
								// renumber so that 1st eq always has an A value,
								// 2nd always has a B value, etc.
								// P: unsorted planes
								// Q: sorted planes
								// R: temporary
								
								Vector4 Q1;
								Vector4 Q2;
								Vector4 Q3;
								Vector4 R1;
								Vector4 R2;
								Vector4 R3;
								
								// require that the first plane have a nonzero x-direction
								if ( abs( P1[0] ) > 0.000001 )
								{
									Q1 = P1;
									R2 = P2;
									R3 = P3;
								}
								else if ( abs( P2[0] ) > 0.000001 )
								{
									Q1 = P2;
									R2 = P1;
									R3 = P3;
								}
								else
								{
									Q1 = P3;
									R2 = P1;
									R3 = P2;
								}
								
								// require that the second plane have a nonzero y-direction
								if ( abs( R2[1] ) > 0.000001 )
								{
									Q2 = R2;
									Q3 = R3;
								}
								else
								{
									Q2 = R3;
									Q3 = R2;
								}
								
								// unpack. need to do this after vectors were rearranged.
								
								float a1 = Q1[0];
								float b1 = Q1[1];
								float c1 = Q1[2];
								float d1 = Q1[3];
								float a2 = Q2[0];
								float b2 = Q2[1];
								float c2 = Q2[2];
								float d2 = Q2[3];
								float a3 = Q3[0];
								float b3 = Q3[1];
								float c3 = Q3[2];
								float d3 = Q3[3];
								
								// check for linear independence == determinant of [Q1,Q2,Q3] != 0
								float dtmnt = a1*(b2*c3 - c2*b3) + b1*(c2*a3 - a2*c3) + c1*(a2*b3 - b2*a3);
								if ( abs( dtmnt ) < 0.000001 )
								{
									// not linearly independent -- planes will never intersect
									// at a single point
									continue;
								}									
								
								float z = ( (a1*b2-a2*b1)*(a1*d3-a3*d1) - (a1*b3-a3*b1)*(a1*d2-a2*d1) ) / ( (a1*b2-a2*b1)*(a1*c3-a3*c1) - (a1*b3-a3*b1)*(a1*c2-a2*c1) );
								float y = ( (a1*d2-a2*d1) - (a1*c2-a2*c1)*z ) / (a1*b2-a2*b1);
								float x = ( d1 - b1*y - c1*z ) / a1;
								// ACP: the determinant test above is not enough to make this
								// point finite.  Each of the three divisions has its own
								// denominator, and when every plane of the triple is nearly
								// parallel to the x axis -- which a flat painted region makes
								// commonplace -- a1 is near zero and x comes out as inf or
								// NaN.  Nothing downstream catches that: the side test below
								// compares with >, which is false for NaN, so a NaN point was
								// accepted as a hull vertex, and the merge loop that follows
								// then found no finite nearest pair and indexed the vertex
								// list with an uninitialised index.  That wrote past the end
								// of the list and corrupted the heap.
								if ( !( std::isfinite( x ) && std::isfinite( y ) && std::isfinite( z ) ) )
									continue;
								Vector3 P = Vector3( x, y, z );
								
								// check if point is on the correct side of all other planes
								QVector<Vector4> idx = hullPlanesShrunk;
								idx.removeAt( k );
								idx.removeAt( j );
								idx.removeAt( i );
								bool isValid = true;
								for ( int m = 0; m < idx.size(); m++ )
								{
									Vector3 normal = Vector3( idx[m] );
									float d = idx[m][3];
									float h = Vector3::dotproduct( normal, P ) - d;
									if ( h > 0.000001 )
									{
										isValid = false;
										break;
									}
								}
								
								if ( isValid )
									hullVertsShrunk.append( Vector4( Vector3( P ), 0 ) );
							}
						}
					}
					
					// sort and remove duplicate normals and vertices
					SortUniqueInPlace( hullPlanesShrunk );
					SortUniqueInPlace( hullVertsShrunk );
					
					// combine nearby vertices.
					// find the distance between every vertex and every other vertex.
						
					// combine the two nearest until the total vertices remaining matches that
					// of the original hull.
						
					// keep track of the number of times a vertex has been combined, so that a
					// weighted average can be used if it is combed additional times.
					
					int N_verts_new = hullVertsShrunk.size();
					QVector<int> avg_weights( N_verts_new, 1 );
					
					while ( N_verts_new > hullVertsInitialCount )
					{
						// find the smallest distance between any two vertices by checking every
						// pair. if the current checked pair is smallest found so far, record
						// that distance and the indices of the two vertices.
						// ACP: -1 so that a search which finds nothing -- fewer than two
						// vertices, or distances that are all NaN -- cannot be mistaken for
						// a search that found the pair at index zero.
						int i_merge = -1, j_merge = -1;
						// begin by setting an initial distance to check against
						float d_merge = INFINITY;
						
						// loop through all pairs
						for ( int i = 0; i < N_verts_new - 1; i++ )
						{
							Vector3 v1 = Vector3( hullVertsShrunk[i] ); // first vertex
							for ( int j = i + 1; j < N_verts_new; j++ )
							{
								Vector3 v2 = Vector3( hullVertsShrunk[j] ); // second vertex
								float d = Vector3::distance( v1, v2 ); // distance between the two
								// if smaller than previously found smallest value, record
								if ( d < d_merge )
								{
									i_merge = i;
									j_merge = j;
									d_merge = d;
								}
							}
						}
						
						if ( i_merge < 0 || j_merge < 0 )
							break;		// no pair to merge; leave the rest as they are

						// combine two vertices with the smallest distance apart
						Vector3 v1 = Vector3( hullVertsShrunk[i_merge] );
						int w1 = avg_weights[i_merge];
						Vector3 v2 = Vector3( hullVertsShrunk[j_merge] );
						int w2 = avg_weights[j_merge];
						
						// weighted average
						Vector3 v_merge = ( v1 * w1 + v2 * w2 ) / ( w1 + w2 );
						int w_merge = w1 + w2;
						
						// record the merged vertex by overwriting the first vertex
						hullVertsShrunk[i_merge] = v_merge;
						avg_weights[i_merge] = w_merge;
						
						// and erase the second vertex
						hullVertsShrunk.removeAt( j_merge );
						avg_weights.removeAt( j_merge );
						
						N_verts_new--;
					}
					
					// sort and remove duplicate normals and vertices
					convex_norms = SortUnique( hullPlanesShrunk );
					convex_verts = SortUnique( hullVertsShrunk );
				}
				else
				{
					// sort and remove duplicate normals and vertices
					convex_norms = SortUnique( hullPlanes );
					convex_verts = SortUnique( hullVerts );
				}
				msShrink += acpStage.elapsed();
				cvsNormCount = convex_norms.size();
				if ( cvsVertCount = convex_verts.size(); cvsVertCount < 4 )
					continue;
				
				for ( int i = 0; i < convex_norms.size(); i++ )
					convex_norms[i][3] = convex_norms[i][3] * -1 - radius;

				/* create the CVS block */
				iCVS = nif->insertNiBlock( "bhkConvexVerticesShape" );

				/* set CVS verts */
				nif->set<uint>( iCVS, "Num Vertices", convex_verts.count() );
				nif->updateArraySize( iCVS, "Vertices" );
				nif->setArray<Vector4>( iCVS, "Vertices", convex_verts );

				/* set CVS norms */
				nif->set<uint>( iCVS, "Num Normals", convex_norms.count() );
				nif->updateArraySize( iCVS, "Normals" );
				nif->setArray<Vector4>( iCVS, "Normals", convex_norms );
			}

			// radius is always 0.1?
			// TODO: Figure out if radius is not arbitrarily set in vanilla NIFs
			nif->set<float>( iCVS, "Radius", radius );

			QModelIndex collisionLink = nif->getIndex( iParent, "Collision Object" );
			QModelIndex collisionObject = nif->getBlockIndex( nif->getLink( collisionLink ) );

			// create bhkCollisionObject
			if ( !collisionObject.isValid() ) {
				collisionObject = nif->insertNiBlock( "bhkCollisionObject" );

				nif->setLink( collisionLink, nif->getBlockNumber( collisionObject ) );
				nif->setLink( collisionObject, "Target", nif->getBlockNumber( iParent ) );
			}

			QModelIndex rigidBodyLink = nif->getIndex( collisionObject, "Body" );
			rigidBody = nif->getBlockIndex( nif->getLink( rigidBodyLink ) );

			// create bhkRigidBody
			if ( !rigidBody.isValid() ) {
				rigidBody = nif->insertNiBlock( "bhkRigidBody" );

				nif->setLink( rigidBodyLink, nif->getBlockNumber( rigidBody ) );
			}

			QPersistentModelIndex shapeLink = nif->getIndex( rigidBody, "Shape" );
			QPersistentModelIndex shape = nif->getBlockIndex( nif->getLink( shapeLink ) );
			NifValue material = nif->getValue( nif->getIndex( shape, "Material" ) );
			
			if ( material.isValid() )
				nif->setItemValue( nif->getItem( iCVS, "Material"), material );

			if ( replaceShape && shape.isValid() ) {
				replaceShape = false;
				nif->setLink( shapeLink, -1 );
				// Remove all old shapes
				spRemoveBranch().castIfApplicable( nif, shape );
				shape = QModelIndex();
			}

			QVector<qint32> shapeLinks;
			bool replace = true;
			if ( shape.isValid() ) {
				shapeLinks = { nif->getBlockNumber( shape ) };

				// ACP: upstream asked here whether to combine into a list
				// shape or replace what is there.  That question could only
				// ever appear with Replace Existing Collision Shapes
				// UNchecked -- checking it removes the old shape a few lines
				// above, leaving nothing to ask about -- so it was asking
				// again, in the opposite direction, something the dialog had
				// already been told, and its "No" contradicted the box the
				// user had just left clear.  The checkbox decides on its own
				// now: unchecked keeps what is there and adds to it, checked
				// replaces it.
				bool isListShape = false;
				if ( nif->blockInherits( shape, "bhkListShape" ) ) {
					isListShape = true;
					shapeLinks = nif->getLinkArray( shape, "Sub Shapes" );
				}

				{
					QModelIndex iListShape = shape;
					if ( !isListShape ) {
						iListShape = nif->insertNiBlock( "bhkListShape" );
						nif->setLink( shapeLink, nif->getBlockNumber( iListShape ) );
					}

					shapeLinks << nif->getBlockNumber( iCVS );
					nif->set<uint>( iListShape, "Num Sub Shapes", shapeLinks.size() );
					nif->updateArraySize( iListShape, "Sub Shapes" );
					nif->setLinkArray( iListShape, "Sub Shapes", shapeLinks );
					nif->set<uint>( iListShape, "Num Filters", shapeLinks.size() );
					nif->updateArraySize( iListShape, "Filters" );
					replace = false;
				}
			}

			if ( replace ) {
				// Replace link
				nif->setLink( shapeLink, nif->getBlockNumber( iCVS ) );
				// Remove all old shapes
				spRemoveBranch().castIfApplicable( nif, shape );
			}

			totalHullVerts += cvsVertCount;
			totalHullNorms += cvsNormCount;
			if ( cvsVertCount > 0 ) {
				Message::append( nullptr, Spell::tr( "Create Convex Shapes" ),
									Spell::tr( "Created hull with %1 vertices, %2 normals" )
									.arg( cvsVertCount ).arg( cvsNormCount ), QMessageBox::Information );
			}
		}

		if ( meshes.size() > 1 )
			nif->restoreState();

		// Where the time actually went, and how many shapes came back.  This
		// goes to the Messages window whether or not a log file is on: a
		// diagnostic you have to know an environment variable to see is a
		// diagnostic nobody sees, which is exactly what happened the first
		// time this was asked for.
		{
			QString	summary =
				QString( "in: %1 verts %2 tris  ->  out: %3 shape(s), %4 hull verts, %5 planes"
						 "  |  gather %6 ms, simplify %7 ms, CoACD %8 ms, qhull %9 ms,"
						 " shrink %10 ms, write %11 ms"
						 "  |  CoACD %12, radius %13, precision %14, max hulls %15,"
						 " threshold %16, MCTS %17/%18/%19, sample res %20,"
						 " preprocess %21 res %22" )
					.arg( inVerts ).arg( inTris )
					.arg( meshes.size() ).arg( totalHullVerts ).arg( totalHullNorms )
					.arg( msGather ).arg( msSimplify ).arg( msCoacd ).arg( msHull )
					.arg( msShrink ).arg( acpT.elapsed() - msHull - msShrink )
					.arg( enableCoACD ? "on" : "off" ).arg( double( radius ) )
					.arg( double( precision ) ).arg( coacd.maxConvexHull )
					.arg( double( coacd.threshold ) )
					.arg( coacd.mctsNodes ).arg( coacd.mctsIteration ).arg( coacd.mctsMaxDepth )
					.arg( coacd.sampleResolution )
					// Measured: these two are the whole cost.  A 50 triangle
					// patch takes 66 ms with preprocessing off and 23 seconds
					// with it on at resolution 200, and the voxel grid does
					// not care how big the mesh is -- 18 triangles cost the
					// same.  Leaving them out of this line is what sent the
					// first reading of it to the wrong conclusion.
					.arg( coacd.preprocessMode == 0 ? "auto" :
							( coacd.preprocessMode == 1 ? "on" : "off" ) )
					.arg( coacd.prepResolution );

			Message::append( nullptr, Spell::tr( "Create Convex Shapes" ), summary,
								QMessageBox::Information );
			acpLog( summary );
		}

		return rigidBody;
	}
};

void spCreateCVS::MeshData::removeDuplicateVertices()
{
	QMap<Vector3, unsigned int>	vertSet;
	QVector<unsigned int>	vertMap;
	vertMap.resize( verts.size() );
	unsigned int	n = 0;
	for ( const Vector3 & v : verts ) {
		qsizetype	j = qsizetype( &v - &(verts.constFirst()) );
		if ( auto i = vertSet.constFind( v ); i != vertSet.constEnd() ) {
			vertMap[j] = i.value();
			continue;
		}
		vertSet.insert( v, n );
		vertMap[j] = n;
		verts[n] = v;
		n++;
	}
	verts.resize( qsizetype( n ) );
	QVector<unsigned int>	newIndices;
	newIndices.reserve( indices.size() );
	for ( qsizetype i = 0; ( i + 3 ) <= indices.size(); i = i + 3 ) {
		unsigned int	v0 = indices.at( i );
		unsigned int	v1 = indices.at( i + 1 );
		unsigned int	v2 = indices.at( i + 2 );
		if ( qsizetype( std::max( std::max( v0, v1 ), v2 ) ) >= vertMap.size() )
			continue;
		v0 = vertMap.at( v0 );
		v1 = vertMap.at( v1 );
		v2 = vertMap.at( v2 );
		if ( v0 == v1 || v0 == v2 || v1 == v2 )
			continue;
		newIndices.append( v0 );
		newIndices.append( v1 );
		newIndices.append( v2 );
	}
	indices = newIndices;
}

float spCreateCVS::getHavokScale( const NifModel * nif )
{
	if ( nif->getBSVersion() >= 170 )
		return 1.0f;
	if ( nif->checkVersion( 0x14020007, 0x14020007 ) && nif->getUserVersion() >= 12 )
		return havokConst * 10.0f;
	return havokConst;
}

void spCreateCVS::getShapeData( QVector<MeshData> & meshes, NifModel * nif, const Node * node, int rootNode,
								const QSet<quint32> * faceFilter, int faceFilterShape )
{
	if ( !node )
		return;
	const Shape *	s = dynamic_cast< const Shape * >( node );
	if ( !s ) {
		const auto &	c = node->getChildren().list();
		for ( auto n : c )
			getShapeData( meshes, nif, n, rootNode, faceFilter, faceFilterShape );
		return;
	}

	if ( s->verts.isEmpty() || s->triangles.isEmpty() )
		return;

	// ACP: with a face filter, only the painted faces of the one shape they
	// were painted on contribute, and only the vertices those faces use --
	// the hull solver is handed the vertex list itself, so an unused vertex
	// left in it would quietly enlarge the hull.  Every other shape under
	// the node is skipped: "from selection" means from the selection.
	if ( faceFilter ) {
		if ( s->id() != faceFilterShape )
			return;

		QList<quint32>	faces( faceFilter->constBegin(), faceFilter->constEnd() );
		std::sort( faces.begin(), faces.end() );		// same faces, same hull

		if ( meshes.isEmpty() )
			meshes.resize( 1 );
		MeshData &	m = meshes.last();
		const Transform &	trans = s->localTrans( rootNode );
		float	havokScale = getHavokScale( nif );
		QHash<quint32, unsigned int>	remap;

		for ( quint32 t : faces ) {
			if ( qsizetype( t ) >= s->triangles.size() )
				continue;
			const Triangle &	tri = s->triangles.at( qsizetype( t ) );
			unsigned int	v[3];
			bool	ok = true;
			for ( int e = 0; e < 3; e++ ) {
				quint32	iOld = quint32( tri[e] );
				if ( qsizetype( iOld ) >= s->verts.size() ) {
					ok = false;
					break;
				}
				if ( auto i = remap.constFind( iOld ); i != remap.constEnd() ) {
					v[e] = i.value();
				} else {
					v[e] = (unsigned int) m.verts.size();
					remap.insert( iOld, v[e] );
					m.verts.append( trans * s->verts.at( qsizetype( iOld ) ) / havokScale );
				}
			}
			if ( ok )
				m.indices << v[0] << v[1] << v[2];
		}
		return;
	}

	if ( meshes.isEmpty() )
		meshes.resize( 1 );
	MeshData &	m = meshes.last();
	qsizetype	vertexOffs = m.verts.size();
	qsizetype	indicesOffs = m.indices.size();
	m.verts.resize( vertexOffs + s->verts.size() );
	const Transform &	trans = s->localTrans( rootNode );
	Vector3 *	vp = m.verts.data() + vertexOffs;
	float	havokScale = getHavokScale( nif );
	for ( const Vector3 & v : s->verts ) {
		*vp = trans * v / havokScale;
		vp++;
	}
	m.indices.resize( indicesOffs + ( s->triangles.size() * 3 ) );
	unsigned int *	tp = m.indices.data() + indicesOffs;
	for ( const Triangle & t : s->triangles ) {
		tp[0] = (unsigned int) vertexOffs + t[0];
		tp[1] = (unsigned int) vertexOffs + t[1];
		tp[2] = (unsigned int) vertexOffs + t[2];
		tp = tp + 3;
	}
}

bool spCreateCVS::createConvexShapes( QVector<MeshData> & meshes, CoACD & coacd )
{
	if ( meshes.isEmpty() )
		return true;
	const MeshData &	m = meshes.constFirst();
	if ( m.verts.isEmpty() || m.indices.isEmpty() )
		return true;

	CoACD::Mesh	coacdInput;
	qsizetype	numVerts = m.verts.size();
	qsizetype	numIndices = m.indices.size();
	qsizetype	numTriangles = numIndices / 3;
	coacdInput.vertices.resize( size_t( numVerts ) );
	coacdInput.indices.resize( size_t( numTriangles ) );
	for ( qsizetype i = 0; i < numVerts; i++ ) {
		coacdInput.vertices[i][0] = m.verts.at( i )[0];
		coacdInput.vertices[i][1] = m.verts.at( i )[1];
		coacdInput.vertices[i][2] = m.verts.at( i )[2];
	}
	for ( qsizetype i = 0; i < numTriangles; i++ ) {
		coacdInput.indices[i][0] = int( m.indices.at( i * 3 ) );
		coacdInput.indices[i][1] = int( m.indices.at( i * 3 + 1 ) );
		coacdInput.indices[i][2] = int( m.indices.at( i * 3 + 2 ) );
	}

	// The decomposition runs on its own thread, because it takes tens of
	// seconds on a weapon -- 46 of them in the reading that prompted this --
	// and a frozen window with no elapsed time and no way out is its own
	// defect, separate from how long the work takes.
	//
	// The library is loaded here, on the GUI thread, for two reasons: the
	// pipe that captures its log has to be in place before the first load,
	// and processMesh() puts up a QMessageBox if the load fails, which from
	// a worker thread would be a GUI call off the GUI thread.
	coacd.verboseLog = AcdProgress::begin();
	{
		QLibrary	probe( QLatin1StringView( "lib_coacd" ) );
		if ( !probe.load() ) {
			Message::critical( nullptr, Spell::tr( "Failed to load CoACD library" ) );
			return false;
		}
	}
	AcdProgress::reset();

	struct AcdJob {
		CoACD	coacd;
		CoACD::Mesh	input;
		std::vector< CoACD::Mesh >	output;
		std::atomic< bool >	done { false };
	};
	// Shared, so that abandoning the job is safe: nothing in the library can
	// stop it, so Cancel stops the waiting and the thread runs on to its own
	// end, releasing the last reference to this when it does.
	auto	job = std::make_shared< AcdJob >();
	job->coacd = coacd;
	job->input = coacdInput;
	std::thread( [job]() {
		job->output = job->coacd.processMesh( job->input );
		job->done.store( true );
	} ).detach();

	QProgressDialog	dlg( Spell::tr( "Decomposing..." ), Spell::tr( "Cancel" ), 0, 0, nullptr );
	dlg.setWindowTitle( Spell::tr( "Create Convex Shapes" ) );
	dlg.setWindowModality( Qt::ApplicationModal );
	dlg.setMinimumDuration( 400 );		// instant jobs should not flash a dialog
	dlg.setAutoClose( false );
	dlg.setAutoReset( false );
	dlg.setMinimumWidth( 460 );

	QElapsedTimer	acdTimer;
	acdTimer.start();
	bool	cancelled = false;
	while ( !job->done.load() ) {
		QString	where = AcdProgress::text();
		if ( where.isEmpty() )
			where = Spell::tr( "working" );
		dlg.setLabelText( Spell::tr( "%1\n\n%2 s elapsed. CoACD cannot be interrupted; Cancel stops"
										" waiting for it and leaves the file untouched." )
							.arg( where ).arg( acdTimer.elapsed() / 1000 ) );
		QCoreApplication::processEvents( QEventLoop::AllEvents, 40 );
		if ( dlg.wasCanceled() ) {
			cancelled = true;
			break;
		}
		QThread::msleep( 40 );
	}
	dlg.close();

	for ( const QString & w : AcdProgress::takeWarnings() ) {
		// CoACD says so itself when it cannot reach the hull count it was
		// given.  That is the answer to "why are there more hulls than I
		// asked for", and it was being discarded with the rest of the log.
		Message::append( nullptr, Spell::tr( "Create Convex Shapes" ),
							Spell::tr( "CoACD: %1" ).arg( w ), QMessageBox::Information );
		acpLog( QStringLiteral( "CoACD: " ) + w );
	}

	if ( cancelled )
		return false;

	std::vector< CoACD::Mesh >	coacdOutput = job->output;
	if ( coacdOutput.empty() )
		return true;

	meshes.clear();
	meshes.resize( qsizetype( coacdOutput.size() ) );
	for ( size_t j = 0; j < coacdOutput.size(); j++ ) {
		const CoACD::Mesh &	o = coacdOutput[j];
		MeshData &	p = meshes[j];
		numVerts = qsizetype( o.vertices.size() );
		numTriangles = qsizetype( o.indices.size() );
		numIndices = numTriangles * 3;
		p.verts.resize( numVerts );
		p.indices.resize( numIndices );
		Vector3 *	vp = p.verts.data();
		for ( qsizetype i = 0; i < numVerts; i++ ) {
			*vp = Vector3( float( o.vertices[i][0] ), float( o.vertices[i][1] ), float( o.vertices[i][2] ) );
			vp++;
		}
		unsigned int *	tp = p.indices.data();
		for ( qsizetype i = 0; i < numTriangles; i++ ) {
			tp[0] = (unsigned int) o.indices[i][0];
			tp[1] = (unsigned int) o.indices[i][1];
			tp[2] = (unsigned int) o.indices[i][2];
			tp = tp + 3;
		}
	}

	return true;
}

void spCreateCVS::addLabel( QBoxLayout * parent, const QString & l )
{
	parent->addWidget( new QLabel( l ) );
}

QDoubleSpinBox * spCreateCVS::addSpinBox( QBoxLayout * parent, const QString & l,
											double v, double minVal, double maxVal, int nDigits )
{
	QHBoxLayout *	hbox = new QHBoxLayout;
	parent->addLayout( hbox );
	QDoubleSpinBox *	o = new QDoubleSpinBox;
	o->setAccelerated( true );
	o->setRange( minVal, maxVal );
	o->setDecimals( nDigits );
	o->setSingleStep( std::pow( 10.0, double( 1 - nDigits ) ) );
	o->setValue( v );
	hbox->addWidget( new QLabel( l ) );
	hbox->addWidget( o );
	return o;
}

QSpinBox * spCreateCVS::addSpinBox( QBoxLayout * parent, const QString & l, int v, int minVal, int maxVal )
{
	QHBoxLayout *	hbox = new QHBoxLayout;
	parent->addLayout( hbox );
	QSpinBox *	o = new QSpinBox;
	o->setAccelerated( true );
	o->setRange( minVal, maxVal );
	o->setSingleStep( 1 );
	o->setValue( v );
	hbox->addWidget( new QLabel( l ) );
	hbox->addWidget( o );
	return o;
}

QCheckBox * spCreateCVS::addCheckBox( QBoxLayout * parent, const QString & l, bool v )
{
	QCheckBox *	o = new QCheckBox( l );
	o->setChecked( v );
	parent->addWidget( o );
	return o;
}

QComboBox * spCreateCVS::addComboBox( QBoxLayout * parent, const QString & l, int v, const QStringList & itemList )
{
	QHBoxLayout *	hbox = new QHBoxLayout;
	parent->addLayout( hbox );
	QComboBox *	o = new QComboBox;
	o->addItems( itemList );
	o->setCurrentIndex( v );
	hbox->addWidget( new QLabel( l ) );
	hbox->addWidget( o );
	return o;
}

bool spCreateCVS::settingsDialog( CoACD & coacd, float & precision, float & radius, float & simplifyMaxError,
									bool & replaceShape, bool & enableCoACD )
{
	{
		QSettings	settings;
		settings.beginGroup( "Spells/Havok/Create Convex Shapes" );
		precision = settings.value( "Precision", 0.25f ).toFloat();
		radius = settings.value( "Radius", 0.05f ).toFloat();
		simplifyMaxError = settings.value( "Simplify Max Error", 0.0f ).toFloat();
		replaceShape = settings.value( "Replace Shape", false ).toBool();
		enableCoACD = settings.value( "Enable CoACD", false ).toBool();
		coacd.loadSettings( settings );
		settings.endGroup();
	}

	// ask for precision
	QDialog dlg;
	QVBoxLayout * vbox = new QVBoxLayout;
	dlg.setLayout( vbox );

	addLabel( vbox, Spell::tr( "Enter the maximum Qhull roundoff error to use (in NIF units)" ) );
	addLabel( vbox, Spell::tr( "Larger values will give a less precise but better performing hull" ) );
	auto precSpin = addSpinBox( vbox, QString(), precision, 0.0, 5.0, 3 );
	auto spnSimplifyMaxError = addSpinBox( vbox, Spell::tr( "Pre-Simplify Max Error (relative to mesh size)" ),
											simplifyMaxError, 0.0, 0.5, 4 );
	auto chkReplaceShape = addCheckBox( vbox, Spell::tr( "Replace Existing Collision Shapes" ), replaceShape );
	auto spnRadius = addSpinBox( vbox, Spell::tr( "Collision Radius (in Havok units)" ), radius, 0.0, 0.5, 4 );

	addLabel( vbox, QString() );

	auto chkEnableCoACD = addCheckBox( vbox, Spell::tr( "Enable CoACD" ), enableCoACD );

	auto spnThreshold = addSpinBox( vbox, Spell::tr( "Threshold" ), coacd.threshold, 0.01, 1.0, 3 );
	auto spnMaxConvexHull = addSpinBox( vbox, Spell::tr( "Max Convex Hull" ), coacd.maxConvexHull, -1, 256 );
	auto chkPreprocessMode = addComboBox( vbox, Spell::tr( "Preprocess Mode" ), coacd.preprocessMode,
											{ Spell::tr( "Auto" ), Spell::tr( "On" ), Spell::tr( "Off" ) } );
	auto spnPrepResolution = addSpinBox( vbox, Spell::tr( "Preprocess Resolution" ), coacd.prepResolution, 10, 1000 );
	auto spnSampleResolution = addSpinBox( vbox, Spell::tr( "Sample Resolution" ), coacd.sampleResolution, 100, 20000 );
	auto spnMCTSNodes = addSpinBox( vbox, Spell::tr( "MCTS Nodes" ), coacd.mctsNodes, 5, 100 );
	auto spnMCTSIteration = addSpinBox( vbox, Spell::tr( "MCTS Iteration" ), coacd.mctsIteration, 10, 1000 );
	auto spnMCTSMaxDepth = addSpinBox( vbox, Spell::tr( "MCTS Max Depth" ), coacd.mctsMaxDepth, 1, 5 );
	auto chkPCA = addCheckBox( vbox, Spell::tr( "Use PCA" ), coacd.pca );
	auto spnMaxCHVertex = addSpinBox( vbox, Spell::tr( "Max Convex Hull Vertex" ), coacd.maxCHVertex, -1, 4096 );
	auto spnExtrudeMargin = addSpinBox( vbox, Spell::tr( "Extrude Margin (in Havok units)" ), coacd.extrudeMargin,
										0.0, 1.0, 4 );
	auto chkApxMode = addComboBox( vbox, Spell::tr( "Approximation Mode" ), coacd.apxMode,
									{ Spell::tr( "Convex Hull" ), Spell::tr( "Box" ) } );
	auto spnSeed = addSpinBox( vbox, Spell::tr( "Random Seed" ), coacd.seed, 0, 0x7FFFFFFF );

	addLabel( vbox, QString() );

	QHBoxLayout * hbox = new QHBoxLayout;
	vbox->addLayout( hbox );

	QPushButton * ok = new QPushButton;
	ok->setText( Spell::tr( "Ok" ) );
	hbox->addWidget( ok );

	QPushButton * cancel = new QPushButton;
	cancel->setText( Spell::tr( "Cancel" ) );
	hbox->addWidget( cancel );

	QObject::connect( ok, &QPushButton::clicked, &dlg, &QDialog::accept );
	QObject::connect( cancel, &QPushButton::clicked, &dlg, &QDialog::reject );

	if ( dlg.exec() != QDialog::Accepted ) {
		return false;
	}

	precision = float( precSpin->value() );
	radius = float( spnRadius->value() );
	simplifyMaxError = float( spnSimplifyMaxError->value() );
	replaceShape = chkReplaceShape->isChecked();
	enableCoACD = chkEnableCoACD->isChecked();

	QSettings	settings;
	settings.beginGroup( "Spells/Havok/Create Convex Shapes" );
	settings.setValue( "Precision", QVariant( precision ) );
	settings.setValue( "Radius", QVariant( radius ) );
	settings.setValue( "Simplify Max Error", QVariant( simplifyMaxError ) );
	settings.setValue( "Replace Shape", QVariant( replaceShape ) );
	settings.setValue( "Enable CoACD", QVariant( enableCoACD ) );
	if ( enableCoACD ) {
		coacd.threshold = float( spnThreshold->value() );
		coacd.maxConvexHull = spnMaxConvexHull->value();
		coacd.preprocessMode = chkPreprocessMode->currentIndex();
		coacd.prepResolution = spnPrepResolution->value();
		coacd.sampleResolution = spnSampleResolution->value();
		coacd.mctsNodes = spnMCTSNodes->value();
		coacd.mctsIteration = spnMCTSIteration->value();
		coacd.mctsMaxDepth = spnMCTSMaxDepth->value();
		coacd.pca = chkPCA->isChecked();
		coacd.merge = ( coacd.maxConvexHull > 0 );
		coacd.maxCHVertex = spnMaxCHVertex->value();
		coacd.decimate = ( coacd.maxCHVertex > 0 );
		coacd.extrudeMargin = float( spnExtrudeMargin->value() );
		coacd.extrude = ( coacd.extrudeMargin >= 0.00005f );
		coacd.apxMode = chkApxMode->currentIndex();
		coacd.seed = spnSeed->value();
		coacd.saveSettings( settings );
	}
	settings.endGroup();

	return true;
}

REGISTER_SPELL( spCreateCVS )


//! Converts a bhkCylinderShape into an equivalent bhkConvexVerticesShape
//!
//! A cylinder is easy to place by hand -- two end points and a radius, every
//! one of them nudgeable -- but Bethesda's games do not use bhkCylinderShape,
//! so one is not safe to ship.  This bakes the cylinder that was positioned
//! on screen into a convex hull that is.
//!
//! The hull is built analytically rather than through Qhull.  The convex hull
//! of a cylinder is just two regular polygons, so there is nothing for a hull
//! solver to discover, and skipping it keeps the vertex order deterministic
//! and sidesteps Qhull's roundoff behaviour at coarse precisions.
//!
//! The ring is CIRCUMSCRIBED about the cylinder rather than inscribed.  An
//! inscribed ring would put every facet inside the shape that was positioned
//! on screen, and collision sitting inside the visible weapon is collision the
//! player never feels in VR.
class spCylinderToConvexHull final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Convert Cylinder to Convex Hull" ); }
	QString page() const override final { return Spell::tr( "Havok" ); }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return nif && nif->isNiBlock( index, "bhkCylinderShape" );
	}

	//! Side count and shell radius, remembered between runs under
	//! Spells/Havok/Convert Cylinder to Convex Hull.
	static bool settingsDialog( int & sides, float & radius );

	QModelIndex cast( NifModel * nif, const QModelIndex & iBlock ) override final;
};

bool spCylinderToConvexHull::settingsDialog( int & sides, float & radius )
{
	{
		QSettings	settings;
		settings.beginGroup( "Spells/Havok/Convert Cylinder to Convex Hull" );
		sides = settings.value( "Sides", 16 ).toInt();
		radius = settings.value( "Radius", 0.001f ).toFloat();
		settings.endGroup();
	}

	QDialog	dlg;
	dlg.setWindowTitle( Spell::tr( "Convert Cylinder to Convex Hull" ) );
	QVBoxLayout *	vbox = new QVBoxLayout;
	dlg.setLayout( vbox );

	spCreateCVS::addLabel( vbox, Spell::tr( "The hull is circumscribed about the cylinder, so it encloses" ) );
	spCreateCVS::addLabel( vbox, Spell::tr( "the shape you positioned instead of cutting inside it." ) );

	auto	spnSides = spCreateCVS::addSpinBox( vbox, Spell::tr( "Sides" ), sides, 6, 64 );
	auto	spnRadius = spCreateCVS::addSpinBox( vbox, Spell::tr( "Collision Radius (in Havok units)" ),
												 double( radius ), 0.0, 0.5, 4 );

	spCreateCVS::addLabel( vbox, QString() );

	QHBoxLayout *	hbox = new QHBoxLayout;
	vbox->addLayout( hbox );

	QPushButton *	ok = new QPushButton;
	ok->setText( Spell::tr( "Ok" ) );
	hbox->addWidget( ok );

	QPushButton *	cancel = new QPushButton;
	cancel->setText( Spell::tr( "Cancel" ) );
	hbox->addWidget( cancel );

	QObject::connect( ok, &QPushButton::clicked, &dlg, &QDialog::accept );
	QObject::connect( cancel, &QPushButton::clicked, &dlg, &QDialog::reject );

	if ( dlg.exec() != QDialog::Accepted )
		return false;

	sides = spnSides->value();
	radius = float( spnRadius->value() );

	QSettings	settings;
	settings.beginGroup( "Spells/Havok/Convert Cylinder to Convex Hull" );
	settings.setValue( "Sides", QVariant( sides ) );
	settings.setValue( "Radius", QVariant( radius ) );
	settings.endGroup();

	return true;
}

QModelIndex spCylinderToConvexHull::cast( NifModel * nif, const QModelIndex & iBlock )
{
	QPersistentModelIndex	iShape( iBlock );
	if ( !iShape.isValid() )
		return {};

	// Vertex A, Vertex B and Cylinder Radius are already in Havok units, and so
	// are a bhkConvexVerticesShape's vertices, so nothing is scaled here.  The
	// fourth component of Vertex A / Vertex B is not part of the shape -- the
	// renderer ignores it -- so it is not carried over.
	Vector3	ptA( nif->get<Vector4>( iShape, "Vertex A" ) );
	Vector3	ptB( nif->get<Vector4>( iShape, "Vertex B" ) );
	float	cylRadius = nif->get<float>( iShape, "Cylinder Radius" );

	Vector3	axis = ptB - ptA;
	float	len = axis.length();

	if ( len < 0.000001f || cylRadius <= 0.0f ) {
		QMessageBox::warning( nullptr, "NifSkope",
			Spell::tr( "This cylinder has no length or no radius, so there is nothing to convert." ) );
		return {};
	}

	int	sides = 16;
	float	radius = 0.001f;

	if ( !settingsDialog( sides, radius ) )
		return {};

	// Havok inflates a convex shape by its radius, so the half spaces are
	// pulled in by that much -- the same convention Create Convex Shapes uses.
	// Pulled in further than the shape is thick, it collapses or turns inside
	// out, with nothing on screen to say so.
	float	inradius = ( cylRadius < len * 0.5f ? cylRadius : len * 0.5f );

	if ( radius >= inradius * 0.9f ) {
		QMessageBox::warning( nullptr, "NifSkope",
			Spell::tr( "A collision radius of %1 is too large for this cylinder. It is only %2 Havok units"
					   " across at its narrowest, so shrinking the half spaces by that much would collapse"
					   " it. Use at most %3, or 0." )
				.arg( double( radius ) ).arg( double( inradius ) ).arg( double( inradius * 0.9f ) ) );
		return {};
	}

	// An orthonormal frame around the cylinder's axis.
	Vector3	u = axis;
	u.normalize();

	Vector3	t( 1.0f, 0.0f, 0.0f );
	if ( fabsf( Vector3::dotproduct( u, t ) ) > 0.9f )
		t = Vector3( 0.0f, 1.0f, 0.0f );

	Vector3	e1 = Vector3::crossproduct( u, t );
	e1.normalize();
	Vector3	e2 = Vector3::crossproduct( u, e1 );

	double	step = 2.0 * PI / double( sides );
	// Circumscribed: each face is tangent to the cylinder at its midpoint, so
	// the ring's corners sit further out than the cylinder's surface, never in.
	float	ringRadius = cylRadius / float( cos( step * 0.5 ) );

	QVector<Vector4>	verts;
	QVector<Vector4>	norms;
	verts.reserve( sides * 2 );
	norms.reserve( sides + 2 );

	for ( int i = 0; i < sides; i++ ) {
		Vector3	p = e1 * float( cos( step * i ) ) + e2 * float( sin( step * i ) );
		Vector3	va = ptA + p * ringRadius;
		Vector3	vb = ptB + p * ringRadius;
		verts.append( Vector4( va[0], va[1], va[2], 0.0f ) );
		verts.append( Vector4( vb[0], vb[1], vb[2], 0.0f ) );

		// The side plane spanning vertices i and i+1 is tangent to the
		// cylinder, so its support distance is exactly the cylinder radius.
		//
		// The stored w is MINUS that distance, which is what nif.xml says and
		// what Bethesda's own meshes hold: checked against three of them, and
		// every stored w was exactly minus the dot product of the normal with
		// the furthest vertex, in Havok units.  (ALPHA 11 shipped this with
		// the opposite sign, from trusting two generators that agree with each
		// other and not with the format.  A wrong sign here renders perfectly
		// and is inside out in the engine, which is why it survived.)
		//
		// Havok inflates the shape by the shell radius, so the plane is pulled
		// in by that much -- a smaller support distance, so a larger w.
		Vector3	n = e1 * float( cos( step * ( double( i ) + 0.5 ) ) )
					+ e2 * float( sin( step * ( double( i ) + 0.5 ) ) );
		norms.append( Vector4( n[0], n[1], n[2],
							   -( Vector3::dotproduct( n, ptA ) + cylRadius ) + radius ) );
	}

	// The two flat caps.
	norms.append( Vector4( u[0], u[1], u[2], -Vector3::dotproduct( u, ptB ) + radius ) );
	norms.append( Vector4( -u[0], -u[1], -u[2], Vector3::dotproduct( u, ptA ) + radius ) );

	// Vanilla files keep both arrays lexicographically sorted.  Neither is
	// indexed by anything else, so reordering them is free.
	std::sort( verts.begin(), verts.end() );
	std::sort( norms.begin(), norms.end() );

	QPersistentModelIndex	iCVS = nif->insertNiBlock( "bhkConvexVerticesShape" );
	if ( !iCVS.isValid() )
		return {};

	nif->set<uint>( iCVS, "Num Vertices", uint( verts.count() ) );
	nif->updateArraySize( iCVS, "Vertices" );
	nif->setArray<Vector4>( iCVS, "Vertices", verts );

	nif->set<uint>( iCVS, "Num Normals", uint( norms.count() ) );
	nif->updateArraySize( iCVS, "Normals" );
	nif->setArray<Vector4>( iCVS, "Normals", norms );

	nif->set<float>( iCVS, "Radius", radius );

	// The material is the cylinder's own, never a default: it is picked per
	// weapon, and a default here is how a dagger material ends up on an axe.
	NifValue	material = nif->getValue( nif->getIndex( iShape, "Material" ) );
	if ( material.isValid() )
		nif->setItemValue( nif->getItem( iCVS, "Material" ), material );

	// Repoint every reference to the cylinder at the hull in one pass, so a
	// rigid body's Shape, a bhkConvexTransformShape wrapper and an entry in a
	// bhkListShape's Sub Shapes array are all handled without being special
	// cased, and a cylinder referenced twice does not leave a dangling link.
	// removeNiBlock then shifts the remaining block numbers down for us.
	int	oldNum = nif->getBlockNumber( iShape );
	QMap<qint32, qint32>	map;
	map.insert( oldNum, nif->getBlockNumber( iCVS ) );
	nif->mapLinks( map );

	nif->removeNiBlock( oldNum );

	return QModelIndex( iCVS );
}

REGISTER_SPELL( spCylinderToConvexHull )


//! Creates a convex hull from the faces selected in the viewport
//!
//! The convex hull of a whole weapon is a slab: it bridges the guard to the
//! blade tip and swallows the grip, and every bit of that bridge is collision
//! in empty air.  Collision for a weapon is therefore always several hulls,
//! and the only real question is which vertices go in which hull.  This
//! answers it by eye: paint the blade in the viewport (Render -> Select
//! Collision Region), then build a hull from exactly those faces.
//!
//! The mesh is never touched.  The selection lives in the Scene, the faces are
//! read out of the shape that is already loaded for rendering, and the only
//! thing written is the new shape -- added to a bhkListShape if the collision
//! object already has one, so regions can be built one at a time.
class spCVSFromRegion final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Create Convex Shape from Selection" ); }
	QString page() const override final { return Spell::tr( "Havok" ); }

	static Scene * getScene( const NifModel * nif )
	{
		if ( NifSkope * w = dynamic_cast< NifSkope * >( const_cast< NifModel * >( nif )->getWindow() ); w ) {
			if ( GLView * ogl = w->getGLView(); ogl )
				return ogl->getScene();
		}
		return nullptr;
	}

	//! The selected shape, if the selection is usable at all.
	static Shape * getRegionShape( const NifModel * nif, Scene * scene )
	{
		if ( !( nif && scene && scene->isSelModeRegion() ) )
			return nullptr;
		if ( scene->regionTris.isEmpty() || scene->regionShapeBlock < 0 )
			return nullptr;

		int	b = scene->regionShapeBlock;
		for ( Shape * s : scene->shapes ) {
			if ( s && s->id() == b && !( s->verts.isEmpty() || s->triangles.isEmpty() ) )
				return s;
		}
		return nullptr;
	}

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		if ( !( nif && nif->getBSVersion() > 0 && index.isValid() ) )
			return false;

		Scene *	scene = getScene( nif );
		Shape *	s = getRegionShape( nif, scene );
		if ( !s )
			return false;

		// Offered on the shape the faces belong to, and on the NiNode the
		// collision would be attached to, so either is a sensible thing to
		// have right-clicked.
		QModelIndex	iBlock = nif->getBlockIndex( index );
		int	b = nif->getBlockNumber( iBlock );
		if ( b < 0 )
			return false;
		int	shapeBlock = scene->regionShapeBlock;
		return ( b == shapeBlock || b == nif->getParent( shapeBlock ) );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final;
};

QModelIndex spCVSFromRegion::cast( NifModel * nif, const QModelIndex & index )
{
	Scene *	scene = getScene( nif );
	Shape *	s = getRegionShape( nif, scene );
	if ( !s )
		return index;

	// The painted faces, and the vertices they use, read now -- before
	// anything below can rebuild the scene -- so that too small a selection is
	// refused here with an explanation instead of quietly producing nothing.
	// Out of range indices are dropped rather than trusted: triangle numbers
	// are not persistent, and a stale one would otherwise read past the end.
	QSet<quint32>	faces;
	QSet<quint32>	usedVerts;
	for ( quint32 t : scene->regionTris ) {
		if ( qsizetype( t ) >= s->triangles.size() )
			continue;
		const Triangle &	tri = s->triangles.at( qsizetype( t ) );
		if ( qsizetype( quint32( tri[0] ) ) >= s->verts.size()
			|| qsizetype( quint32( tri[1] ) ) >= s->verts.size()
			|| qsizetype( quint32( tri[2] ) ) >= s->verts.size() ) {
			continue;
		}
		faces.insert( t );
		for ( int e = 0; e < 3; e++ )
			usedVerts.insert( quint32( tri[e] ) );
	}

	if ( faces.size() < 2 || usedVerts.size() < 4 ) {
		QMessageBox::warning( nullptr, "NifSkope",
			Spell::tr( "The selection covers %1 faces and %2 vertices. A convex hull needs at least four"
					   " vertices that are not all in one plane -- paint more of the mesh, or press B to"
					   " grow the selection." )
				.arg( faces.size() ).arg( usedVerts.size() ) );
		return index;
	}

	int	shapeBlockNum = s->id();
	QModelIndex	shapeBlock = nif->getBlockIndex( shapeBlockNum );

	// Nothing may hold a Shape pointer across the generation below.  It edits
	// the nif, which marks the scene for a rebuild, and it opens dialogs,
	// whose event loops let a repaint through -- and that repaint is what
	// performs the rebuild, deleting every Shape in the scene.  An earlier
	// version narrowed this Shape's own triangle list for the duration and put
	// it back afterwards; putting it back wrote into freed memory and
	// corrupted the heap, which crashed NifSkope minutes later somewhere
	// unrelated.  So the selection is passed down as a filter instead, and the
	// pointer is dropped here, where the compiler will catch its reuse.
	s = nullptr;
	scene = nullptr;

	// Rather than keeping a second hull generator in step with the first, this
	// runs the ordinary Create Convex Shapes spell -- its dialog, its Qhull
	// settings, its CoACD decomposition, its vertex merging, its attach logic
	// -- over just the painted faces.
	spCreateCVS	gen;
	gen.acpFaceFilter = &faces;
	gen.acpFaceFilterShape = shapeBlockNum;

	QModelIndex	result = gen.cast( nif, shapeBlock );

	// The selection stays painted.  A region usually needs a second look --
	// grow it, add the back faces, build again -- and the hull that was just
	// made is easy to mistake for the selection it came from.  It is cleared
	// only when asked for: Clear Painted Selection on the Havok page, or Esc.
	return result;
}

REGISTER_SPELL( spCVSFromRegion )


//! Throws away the painted face selection
//!
//! Esc does the same from the viewport, but the viewport has to have focus for
//! that, and the obvious place to look for it is the menu you reached to build
//! the hull from.
class spClearRegionSelection final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Clear Painted Selection" ); }
	QString page() const override final { return Spell::tr( "Havok" ); }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		if ( !( nif && index.isValid() ) )
			return false;

		Scene *	scene = spCVSFromRegion::getScene( nif );
		if ( !( scene && scene->isSelModeRegion() && scene->regionShapeBlock >= 0
				&& !scene->regionTris.isEmpty() ) )
			return false;

		int	b = nif->getBlockNumber( nif->getBlockIndex( index ) );
		if ( b < 0 )
			return false;
		int	shapeBlock = scene->regionShapeBlock;
		return ( b == shapeBlock || b == nif->getParent( shapeBlock ) );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		if ( Scene * scene = spCVSFromRegion::getScene( nif ); scene ) {
			scene->clearRegionSelection();
			if ( NifSkope * w = dynamic_cast< NifSkope * >( nif->getWindow() ); w ) {
				if ( GLView * ogl = w->getGLView(); ogl )
					ogl->update();
			}
		}
		return index;
	}
};

REGISTER_SPELL( spClearRegionSelection )


// ---------------------------------------------------------------------------
// ACP: shared plumbing for the spells below.
// ---------------------------------------------------------------------------

//! Add `iAdded` to the collision `iSibling` already belongs to.
//!
//! The rules are the ones Create Convex Shapes follows at its own write site:
//! an existing bhkListShape gains a member, a lone shape is wrapped in a new
//! list together with the newcomer.  That code is inline in spCreateCVS::cast
//! and relied on by the whole generator, so it is reproduced here rather than
//! refactored out of it -- the same call this fork already made once, for the
//! combine prompt.
//!
//! Block numbers shift when a block is inserted, so every number is taken
//! fresh from a QPersistentModelIndex at the moment it is used.
//!
//! Returns false, leaving `iAdded` in the file but attached to nothing, when
//! the sibling is itself unreferenced.
static bool acpAttachBeside( NifModel * nif, const QPersistentModelIndex & iSibling,
							 const QPersistentModelIndex & iAdded )
{
	if ( !( nif && iSibling.isValid() && iAdded.isValid() ) )
		return false;

	auto	appendTo = [nif, &iAdded] ( const QModelIndex & iList ) -> bool
	{
		QVector<qint32>	subs = nif->getLinkArray( iList, "Sub Shapes" );
		subs << nif->getBlockNumber( iAdded );
		nif->set<uint>( iList, "Num Sub Shapes", uint( subs.size() ) );
		nif->updateArraySize( iList, "Sub Shapes" );
		nif->setLinkArray( iList, "Sub Shapes", subs );
		// Filters is parallel to Sub Shapes; leaving it short writes a file
		// that reads back with one shape missing its filter.
		nif->set<uint>( iList, "Num Filters", uint( subs.size() ) );
		nif->updateArraySize( iList, "Filters" );
		return true;
	};

	// The sibling IS the list -- which is the case when the caller handed us
	// the collision's root shape rather than one of its members.
	if ( nif->blockInherits( iSibling, "bhkListShape" ) )
		return appendTo( iSibling );

	int	sibling = nif->getBlockNumber( iSibling );
	int	n = nif->getBlockCount();

	// The sibling is a member of a list.
	for ( int b = 0; b < n; b++ ) {
		QModelIndex	iB = nif->getBlockIndex( b );
		if ( !nif->blockInherits( iB, "bhkListShape" ) )
			continue;
		if ( !nif->getLinkArray( iB, "Sub Shapes" ).contains( sibling ) )
			continue;
		return appendTo( iB );
	}

	// The sibling hangs directly off a rigid body: wrap both in a new list.
	for ( int b = 0; b < n; b++ ) {
		QPersistentModelIndex	iHolder( nif->getBlockIndex( b ) );
		QModelIndex	iLink = nif->getIndex( iHolder, "Shape" );
		if ( !( iLink.isValid() && nif->getLink( iLink ) == sibling ) )
			continue;

		QPersistentModelIndex	iList( nif->insertNiBlock( "bhkListShape" ) );
		if ( !iList.isValid() )
			return false;

		QVector<qint32>	subs;
		subs << nif->getBlockNumber( iSibling ) << nif->getBlockNumber( iAdded );
		nif->set<uint>( iList, "Num Sub Shapes", uint( subs.size() ) );
		nif->updateArraySize( iList, "Sub Shapes" );
		nif->setLinkArray( iList, "Sub Shapes", subs );
		nif->set<uint>( iList, "Num Filters", uint( subs.size() ) );
		nif->updateArraySize( iList, "Filters" );

		// A list carries a Material of its own.  It is taken from the shape
		// that was already there, never defaulted: the material is chosen per
		// weapon, and a default here is how a dagger material ends up on an axe.
		NifValue	material = nif->getValue( nif->getIndex( iSibling, "Material" ) );
		if ( material.isValid() ) {
			if ( NifItem * it = nif->getItem( iList, "Material" ); it )
				nif->setItemValue( it, material );
		}

		nif->setLink( nif->getIndex( iHolder, "Shape" ), nif->getBlockNumber( iList ) );
		return true;
	}

	return false;
}

//! An independent copy of a bhkConvexVerticesShape, as a new block.
//!
//! Everything is read before the insert, because inserting renumbers blocks.
static QModelIndex acpCloneHull( NifModel * nif, const QModelIndex & iSrc )
{
	QVector<Vector4>	verts = nif->getArray<Vector4>( iSrc, "Vertices" );
	QVector<Vector4>	norms = nif->getArray<Vector4>( iSrc, "Normals" );
	float	radius = nif->get<float>( iSrc, "Radius" );
	NifValue	material = nif->getValue( nif->getIndex( iSrc, "Material" ) );

	if ( verts.size() < 4 )
		return {};

	QModelIndex	iNew = nif->insertNiBlock( "bhkConvexVerticesShape" );
	if ( !iNew.isValid() )
		return {};

	nif->set<uint>( iNew, "Num Vertices", uint( verts.size() ) );
	nif->updateArraySize( iNew, "Vertices" );
	nif->setArray<Vector4>( iNew, "Vertices", verts );

	nif->set<uint>( iNew, "Num Normals", uint( norms.size() ) );
	nif->updateArraySize( iNew, "Normals" );
	nif->setArray<Vector4>( iNew, "Normals", norms );

	nif->set<float>( iNew, "Radius", radius );

	if ( material.isValid() ) {
		if ( NifItem * it = nif->getItem( iNew, "Material" ); it )
			nif->setItemValue( it, material );
	}

	return iNew;
}


//! Mirrors a convex hull across one of the shape space's own axis planes,
//! leaving the original where it is and adding the reflection beside it.
//!
//! A crossguard, a pair of quillons, the two wings of an axe head: symmetric
//! parts are where this fork's remaining error lives, and building one side
//! well then reflecting it is both half the work and exactly symmetric, which
//! hand-building the second side never is.
//!
//! THE HALF SPACES NEED NO RECOMPUTING.  Reflecting through the plane
//! `axis = 0` negates one component of every vertex and of every normal, and
//! the dot product of two reflected vectors equals the dot product of the
//! originals -- so each plane's support distance, and with it the stored w,
//! comes out identical.  That holds whatever convention the file's w follows,
//! the inverted sign of anything built before 2026-11-29 included, so a
//! mirror cannot quietly change a hull's convention in either direction.
//!
//! A reflection reverses orientation, and a convex hull has no winding to
//! reverse: the vertices are a set and the planes are stated outright.
class spAcpMirrorHull : public Spell
{
public:
	virtual int mirrorAxis() const = 0;
	virtual QString axisName() const = 0;

	QString name() const override { return Spell::tr( "Mirror Hull Across %1" ).arg( axisName() ); }
	QString page() const override { return Spell::tr( "Havok" ); }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override
	{
		return nif && nif->isNiBlock( index, "bhkConvexVerticesShape" );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & iBlock ) override
	{
		QPersistentModelIndex	iSrc( iBlock );
		if ( !iSrc.isValid() )
			return {};

		QPersistentModelIndex	iNew( acpCloneHull( nif, iSrc ) );
		if ( !iNew.isValid() ) {
			QMessageBox::warning( nullptr, "NifSkope",
				Spell::tr( "This shape has fewer than four vertices, so there is nothing to mirror." ) );
			return {};
		}

		unsigned int	c = (unsigned int) mirrorAxis();

		QVector<Vector4>	verts = nif->getArray<Vector4>( iNew, "Vertices" );
		for ( int i = 0; i < verts.size(); i++ )
			verts[i][c] = -verts[i][c];
		nif->setArray<Vector4>( iNew, "Vertices", verts );

		QVector<Vector4>	norms = nif->getArray<Vector4>( iNew, "Normals" );
		for ( int i = 0; i < norms.size(); i++ )
			norms[i][c] = -norms[i][c];
		nif->setArray<Vector4>( iNew, "Normals", norms );

		if ( !acpAttachBeside( nif, iSrc, iNew ) ) {
			QMessageBox::warning( nullptr, "NifSkope",
				Spell::tr( "The mirrored hull was created, but nothing in this file references the shape"
						   " it was mirrored from, so there was no collision to add it to. It is the"
						   " last block in the file; link it up by hand." ) );
		}

		return QModelIndex( iNew );
	}
};

class spAcpMirrorHullX final : public spAcpMirrorHull
{
public:
	int mirrorAxis() const override final { return 0; }
	QString axisName() const override final { return QStringLiteral( "X" ); }
};

class spAcpMirrorHullY final : public spAcpMirrorHull
{
public:
	int mirrorAxis() const override final { return 1; }
	QString axisName() const override final { return QStringLiteral( "Y" ); }
};

class spAcpMirrorHullZ final : public spAcpMirrorHull
{
public:
	int mirrorAxis() const override final { return 2; }
	QString axisName() const override final { return QStringLiteral( "Z" ); }
};

REGISTER_SPELL( spAcpMirrorHullX )
REGISTER_SPELL( spAcpMirrorHullY )
REGISTER_SPELL( spAcpMirrorHullZ )


//! An unmirrored copy of a convex hull, in the same place.
//!
//! On its own this does nothing visible -- the copy sits exactly on top of the
//! original.  It is the first half of building a repeated part: duplicate
//! three times, then turn each copy 90 degrees with Shift + X/Y/Z, which is
//! how a four-flanged mace head is made out of one well-fitted flange.
class spAcpDuplicateHull final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Duplicate Hull" ); }
	QString page() const override final { return Spell::tr( "Havok" ); }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return nif && nif->isNiBlock( index, "bhkConvexVerticesShape" );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & iBlock ) override final
	{
		QPersistentModelIndex	iSrc( iBlock );
		if ( !iSrc.isValid() )
			return {};

		QPersistentModelIndex	iNew( acpCloneHull( nif, iSrc ) );
		if ( !iNew.isValid() ) {
			QMessageBox::warning( nullptr, "NifSkope",
				Spell::tr( "This shape has fewer than four vertices, so there is nothing to duplicate." ) );
			return {};
		}

		if ( !acpAttachBeside( nif, iSrc, iNew ) ) {
			QMessageBox::warning( nullptr, "NifSkope",
				Spell::tr( "The copy was created, but nothing in this file references the shape it was"
						   " copied from, so there was no collision to add it to. It is the last block"
						   " in the file; link it up by hand." ) );
		}

		return QModelIndex( iNew );
	}
};

REGISTER_SPELL( spAcpDuplicateHull )


//! The shape a NiNode's collision hangs off: NiNode -> Collision Object ->
//! Body -> Shape.  Invalid when the node carries no collision yet.
static QModelIndex acpCollisionRootShape( NifModel * nif, const QModelIndex & iNode )
{
	if ( !( nif && iNode.isValid() ) )
		return {};
	qint32	col = nif->getLink( iNode, "Collision Object" );
	if ( col < 0 )
		return {};
	qint32	body = nif->getLink( nif->getBlockIndex( col ), "Body" );
	if ( body < 0 )
		return {};
	qint32	shape = nif->getLink( nif->getBlockIndex( body ), "Shape" );
	if ( shape < 0 )
		return {};
	return nif->getBlockIndex( shape );
}

//! The material already in use on this weapon's collision, taken from the
//! root shape or, when that is a list, from its first member.
//!
//! Never defaulted.  The material is chosen per weapon, and a default here is
//! how a dagger material ends up on an axe.
static NifValue acpCollisionMaterial( NifModel * nif, const QModelIndex & iRoot )
{
	if ( !( nif && iRoot.isValid() ) )
		return NifValue();
	if ( nif->blockInherits( iRoot, "bhkListShape" ) ) {
		QVector<qint32>	subs = nif->getLinkArray( iRoot, "Sub Shapes" );
		for ( qint32 b : subs ) {
			NifValue	v = nif->getValue( nif->getIndex( nif->getBlockIndex( b ), "Material" ) );
			if ( v.isValid() )
				return v;
		}
	}
	return nif->getValue( nif->getIndex( iRoot, "Material" ) );
}

//! The dominant eigenvector of a symmetric 3x3 matrix, by cyclic Jacobi
//! rotation.  `m` is consumed.
//!
//! Jacobi rather than anything cleverer because the matrix is 3x3 and
//! symmetric, so it always converges, has no pivoting to get wrong, and needs
//! no library.  Sweeps are capped in case a degenerate input never settles.
static Vector3 acpDominantAxis( double m[3][3] )
{
	double	v[3][3] = { { 1.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 }, { 0.0, 0.0, 1.0 } };

	for ( int sweep = 0; sweep < 32; sweep++ ) {
		double	off = m[0][1] * m[0][1] + m[0][2] * m[0][2] + m[1][2] * m[1][2];
		if ( off < 1.0e-20 )
			break;
		for ( int p = 0; p < 2; p++ ) {
			for ( int q = p + 1; q < 3; q++ ) {
				if ( fabs( m[p][q] ) < 1.0e-22 )
					continue;
				double	theta = ( m[q][q] - m[p][p] ) / ( 2.0 * m[p][q] );
				double	t = ( theta >= 0.0 ? 1.0 : -1.0 )
				            / ( fabs( theta ) + sqrt( theta * theta + 1.0 ) );
				double	c = 1.0 / sqrt( t * t + 1.0 );
				double	s = t * c;
				for ( int k = 0; k < 3; k++ ) {
					double	a = m[k][p], b = m[k][q];
					m[k][p] = c * a - s * b;
					m[k][q] = s * a + c * b;
				}
				for ( int k = 0; k < 3; k++ ) {
					double	a = m[p][k], b = m[q][k];
					m[p][k] = c * a - s * b;
					m[q][k] = s * a + c * b;
				}
				for ( int k = 0; k < 3; k++ ) {
					double	a = v[k][p], b = v[k][q];
					v[k][p] = c * a - s * b;
					v[k][q] = s * a + c * b;
				}
			}
		}
	}

	int	best = 0;
	for ( int i = 1; i < 3; i++ ) {
		if ( m[i][i] > m[best][best] )
			best = i;
	}
	Vector3	a( float( v[0][best] ), float( v[1][best] ), float( v[2][best] ) );
	a.normalize();
	return a;
}


//! Fits a capsule to the painted faces.
//!
//! The paint tool could only ever make hulls, which left the one part of a
//! weapon that is always a capsule -- the haft, the grip -- as the one part
//! painting could not build.
//!
//! THE RADIUS IS INSCRIBED, NOT ENCLOSING, and that is deliberately the
//! opposite of the rule hulls follow.  A grip is a narrow waist between a
//! pommel and a guard; the toolkit's own workflow notes name a fat capsule as
//! the defect outright, and record that enlarging one to cover the handle put
//! collision outside the handle, which is what the player actually feels.  So
//! the suggested radius is the SMALLEST perpendicular distance from the fitted
//! axis to a painted vertex: the largest capsule that still fits inside.
//!
//! It is only suggested.  A single stray vertex near the axis -- an end cap's
//! centre point is the classic one, and it has cost this project a build
//! before -- drags the minimum down with nothing on screen to say so, so the
//! dialog prints the smallest, median and largest distance together and lets
//! the number be overridden before anything is written.
//!
//! THE END POINTS ARE THE PAINTED EXTENT, not pulled in by the radius.  Havok
//! caps a capsule with a hemisphere at each end, so the shape does reach half
//! a radius past them -- into the pommel and the guard, which have collision
//! of their own.  That matches what build_sword does with its seams, and it
//! is the whole reason this is worth having: the seam is cut below the
//! pommel's flare, so the fitted capsule comes out SHORT of the part the hand
//! closes on, and two attempts to detect the grip tube numerically were both
//! backed out for returning nonsense.  Painting it is that detection, by eye.
class spAcpCapsuleFromRegion final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Create Capsule from Selection" ); }
	QString page() const override final { return Spell::tr( "Havok" ); }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		if ( !( nif && nif->getBSVersion() > 0 && index.isValid() ) )
			return false;

		Scene *	scene = spCVSFromRegion::getScene( nif );
		Shape *	s = spCVSFromRegion::getRegionShape( nif, scene );
		if ( !s )
			return false;

		QModelIndex	iBlock = nif->getBlockIndex( index );
		int	b = nif->getBlockNumber( iBlock );
		if ( b < 0 )
			return false;
		int	shapeBlock = scene->regionShapeBlock;
		return ( b == shapeBlock || b == nif->getParent( shapeBlock ) );
	}

	static bool settingsDialog( float & radius, float rMin, float rMed, float rMax,
								float length, int nVerts );

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final;
};

bool spAcpCapsuleFromRegion::settingsDialog( float & radius, float rMin, float rMed, float rMax,
											 float length, int nVerts )
{
	QDialog	dlg;
	dlg.setWindowTitle( Spell::tr( "Create Capsule from Selection" ) );
	QVBoxLayout *	vbox = new QVBoxLayout;
	dlg.setLayout( vbox );

	spCreateCVS::addLabel( vbox, Spell::tr( "Fitted to %1 painted vertices." ).arg( nVerts ) );
	spCreateCVS::addLabel( vbox, Spell::tr( "Axis length %1 Havok units, end to end." )
							.arg( double( length ), 0, 'f', 4 ) );
	spCreateCVS::addLabel( vbox, Spell::tr( "Distance from the axis: smallest %1, median %2, largest %3." )
							.arg( double( rMin ), 0, 'f', 4 )
							.arg( double( rMed ), 0, 'f', 4 )
							.arg( double( rMax ), 0, 'f', 4 ) );
	spCreateCVS::addLabel( vbox, Spell::tr( "The radius is the largest capsule that stays INSIDE the" ) );
	spCreateCVS::addLabel( vbox, Spell::tr( "painted surface, so it defaults to the smallest distance." ) );
	spCreateCVS::addLabel( vbox, Spell::tr( "If that is far below the median, a stray vertex near the" ) );
	spCreateCVS::addLabel( vbox, Spell::tr( "axis is pulling it down -- an end cap's centre, usually." ) );
	spCreateCVS::addLabel( vbox, QString() );

	auto	spnRadius = spCreateCVS::addSpinBox( vbox, Spell::tr( "Radius (in Havok units)" ),
												 double( radius ), 0.0001, 100.0, 4 );

	spCreateCVS::addLabel( vbox, QString() );

	QHBoxLayout *	hbox = new QHBoxLayout;
	vbox->addLayout( hbox );

	QPushButton *	ok = new QPushButton;
	ok->setText( Spell::tr( "Ok" ) );
	hbox->addWidget( ok );

	QPushButton *	cancel = new QPushButton;
	cancel->setText( Spell::tr( "Cancel" ) );
	hbox->addWidget( cancel );

	QObject::connect( ok, &QPushButton::clicked, &dlg, &QDialog::accept );
	QObject::connect( cancel, &QPushButton::clicked, &dlg, &QDialog::reject );

	if ( dlg.exec() != QDialog::Accepted )
		return false;

	radius = float( spnRadius->value() );
	return true;
}

QModelIndex spAcpCapsuleFromRegion::cast( NifModel * nif, const QModelIndex & index )
{
	Scene *	scene = spCVSFromRegion::getScene( nif );
	Shape *	s = spCVSFromRegion::getRegionShape( nif, scene );
	if ( !s )
		return index;

	// The NiNode the collision belongs to, which is also the frame the painted
	// vertices have to be expressed in.
	QModelIndex	iBlock = nif->getBlockIndex( index );
	QPersistentModelIndex	iParent( iBlock );
	if ( !nif->blockInherits( iParent, "NiNode" ) ) {
		iParent = nif->getBlockIndex( nif->getParent( iBlock ) );
		if ( !( iParent.isValid() && nif->blockInherits( iParent, "NiNode" ) ) )
			return index;
	}

	// Gathered NOW, before any dialog can run an event loop: a repaint
	// rebuilds the scene and deletes every Shape in it, and writing through a
	// Shape pointer afterwards corrupted the heap once already.
	QVector<Vector3>	pts;
	{
		const Transform &	trans = s->localTrans( nif->getBlockNumber( iParent ) );
		float	havokScale = spCreateCVS::getHavokScale( nif );
		QSet<quint32>	usedVerts;
		for ( quint32 t : scene->regionTris ) {
			if ( qsizetype( t ) >= s->triangles.size() )
				continue;
			const Triangle &	tri = s->triangles.at( qsizetype( t ) );
			for ( int e = 0; e < 3; e++ ) {
				quint32	iv = quint32( tri[e] );
				if ( qsizetype( iv ) < s->verts.size() )
					usedVerts.insert( iv );
			}
		}
		QList<quint32>	ordered( usedVerts.constBegin(), usedVerts.constEnd() );
		std::sort( ordered.begin(), ordered.end() );	// same selection, same fit
		pts.reserve( ordered.size() );
		for ( quint32 iv : ordered )
			pts.append( trans * s->verts.at( qsizetype( iv ) ) / havokScale );
	}
	s = nullptr;
	scene = nullptr;

	if ( pts.size() < 6 ) {
		QMessageBox::warning( nullptr, "NifSkope",
			Spell::tr( "The selection covers %1 vertices. A capsule needs an axis to fit, so paint more"
					   " of the part -- along its length, not across it -- or press B to grow the"
					   " selection." ).arg( pts.size() ) );
		return index;
	}

	// Centroid, then the covariance matrix of the painted cloud.  Its dominant
	// eigenvector is the direction the cloud is most spread along, which for a
	// grip or a haft is the axis down it.
	Vector3	c( 0.0f, 0.0f, 0.0f );
	for ( const Vector3 & p : pts )
		c = c + p;
	c = c / float( pts.size() );

	double	cov[3][3] = { { 0.0, 0.0, 0.0 }, { 0.0, 0.0, 0.0 }, { 0.0, 0.0, 0.0 } };
	for ( const Vector3 & p : pts ) {
		double	d[3] = { double( p[0] - c[0] ), double( p[1] - c[1] ), double( p[2] - c[2] ) };
		for ( int i = 0; i < 3; i++ ) {
			for ( int j = 0; j < 3; j++ )
				cov[i][j] += d[i] * d[j];
		}
	}

	Vector3	axis = acpDominantAxis( cov );
	if ( axis.length() < 0.5f ) {
		QMessageBox::warning( nullptr, "NifSkope",
			Spell::tr( "No axis could be fitted to this selection." ) );
		return index;
	}

	// The painted extent along the axis, and the perpendicular distances.
	float	tMin = 3.0e38f, tMax = -3.0e38f;
	QVector<float>	perp;
	perp.reserve( pts.size() );
	for ( const Vector3 & p : pts ) {
		Vector3	rel = p - c;
		float	t = Vector3::dotproduct( rel, axis );
		if ( t < tMin )
			tMin = t;
		if ( t > tMax )
			tMax = t;
		perp.append( ( rel - axis * t ).length() );
	}

	QVector<float>	sorted = perp;
	std::sort( sorted.begin(), sorted.end() );
	float	rMin = sorted.first();
	float	rMax = sorted.last();
	float	rMed = sorted.at( sorted.size() / 2 );

	float	length = tMax - tMin;
	if ( length < 1.0e-5f ) {
		QMessageBox::warning( nullptr, "NifSkope",
			Spell::tr( "The painted faces have no extent along the fitted axis, so there is no capsule"
					   " to make from them." ) );
		return index;
	}

	float	radius = rMin;
	if ( radius < 0.0001f )
		radius = 0.0001f;
	if ( !settingsDialog( radius, rMin, rMed, rMax, length, int( pts.size() ) ) )
		return index;

	Vector3	p1 = c + axis * tMin;
	Vector3	p2 = c + axis * tMax;

	QPersistentModelIndex	iRoot( acpCollisionRootShape( nif, iParent ) );
	NifValue	material = acpCollisionMaterial( nif, iRoot );

	QPersistentModelIndex	iCap( nif->insertNiBlock( "bhkCapsuleShape" ) );
	if ( !iCap.isValid() )
		return index;

	nif->set<Vector3>( iCap, "First Point", p1 );
	nif->set<Vector3>( iCap, "Second Point", p2 );
	// A capsule stores its radius three times and all three must agree, or the
	// shape renders and collides inconsistently.
	nif->set<float>( iCap, "Radius", radius );
	nif->set<float>( iCap, "Radius 1", radius );
	nif->set<float>( iCap, "Radius 2", radius );

	if ( material.isValid() ) {
		if ( NifItem * it = nif->getItem( iCap, "Material" ); it )
			nif->setItemValue( it, material );
	}

	if ( !( iRoot.isValid() && acpAttachBeside( nif, iRoot, iCap ) ) ) {
		QMessageBox::warning( nullptr, "NifSkope",
			Spell::tr( "The capsule was created, but this node carries no collision to add it to, so it"
					   " is the last block in the file and is linked to nothing. Its material is"
					   " NifSkope's default rather than this weapon's -- set both by hand." ) );
	}

	// The selection stays painted, as it does after a hull: a region usually
	// wants a second look, and the shape just made is easy to mistake for the
	// faces it came from.  Esc, or Clear Painted Selection, drops it.
	return QModelIndex( iCap );
}

REGISTER_SPELL( spAcpCapsuleFromRegion )


//! Transforms Havok constraints
class spConstraintHelper final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "A -> B" ); }
	QString page() const override final { return Spell::tr( "Havok" ); }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		static QStringList blockNames = {
				  "bhkMalleableConstraint",
				  "bhkBreakableConstraint",
				  "bhkRagdollConstraint",
				  "bhkLimitedHingeConstraint",
				  "bhkHingeConstraint",
				  "bhkPrismaticConstraint"
		};
		return nif && nif->isNiBlock( nif->getBlockIndex( index ), blockNames );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		QModelIndex iConstraint = nif->getBlockIndex( index );
		QString name = nif->itemName( iConstraint );

		if ( name == "bhkMalleableConstraint" || name == "bhkBreakableConstraint" ) {
			if ( nif->getIndex( iConstraint, "Ragdoll" ).isValid() ) {
				name = "bhkRagdollConstraint";
			} else if ( nif->getIndex( iConstraint, "Limited Hinge" ).isValid() ) {
				name = "bhkLimitedHingeConstraint";
			} else if ( nif->getIndex( iConstraint, "Hinge" ).isValid() ) {
				name = "bhkHingeConstraint";
			}
		}

		QModelIndex iBodyA = nif->getBlockIndex( nif->getLink( bhkGetEntity( nif, iConstraint, "Entity A" ) ), "bhkRigidBody" );
		QModelIndex iBodyB = nif->getBlockIndex( nif->getLink( bhkGetEntity( nif, iConstraint, "Entity B" ) ), "bhkRigidBody" );

		if ( !iBodyA.isValid() || !iBodyB.isValid() ) {
			Message::warning( nullptr, Spell::tr( "Couldn't find the bodies for this constraint." ) );
			return index;
		}

		Transform transA = bhkBodyTrans( nif, iBodyA );
		Transform transB = bhkBodyTrans( nif, iBodyB );

		QModelIndex iConstraintData;
		if ( name == "bhkLimitedHingeConstraint" ) {
			iConstraintData = nif->getIndex( iConstraint, "Limited Hinge" );
			if ( !iConstraintData.isValid() )
				iConstraintData = iConstraint;
		} else if ( name == "bhkRagdollConstraint" ) {
			iConstraintData = nif->getIndex( iConstraint, "Ragdoll" );
			if ( !iConstraintData.isValid() )
				iConstraintData = iConstraint;
		} else if ( name == "bhkHingeConstraint" ) {
			iConstraintData = nif->getIndex( iConstraint, "Hinge" );
			if ( !iConstraintData.isValid() )
				iConstraintData = iConstraint;
		}

		if ( !iConstraintData.isValid() )
			return index;

		Matrix r1 = transA.rotation;
		Matrix r2 = transB.rotation.inverted();

		Vector3 pivot = Vector3( nif->get<Vector4>( iConstraintData, "Pivot A" ) );
		pivot = transA * pivot;
		pivot = r2 * ( pivot - transB.translation ) / transB.scale;
		nif->set<Vector4>( iConstraintData, "Pivot B", Vector4( pivot ) );

		const char * axisA = nullptr, * axisB = nullptr, * twistA = nullptr, * twistB = nullptr;
		const char * twistA2 = nullptr, * twistB2 = nullptr, * motorA = nullptr, * motorB = nullptr;
		if ( name.endsWith( QLatin1StringView("HingeConstraint") ) ) {
			axisA = "Axis A";
			axisB = "Axis B";
			twistA = "Perp Axis In A1";
			twistB = "Perp Axis In B1";
			twistA2 = "Perp Axis In A2";
			twistB2 = "Perp Axis In B2";
		} else if ( name == "bhkRagdollConstraint" ) {
			axisA = "Plane A";
			axisB = "Plane B";
			twistA = "Twist A";
			twistB = "Twist B";
			motorA = "Motor A";
			motorB = "Motor B";
		}

		if ( !( axisA && axisB && twistA && twistB ) )
			return index;

		auto axis = FloatVector4( nif->get<Vector4>( iConstraintData, axisA ) );
		auto twist = FloatVector4( nif->get<Vector4>( iConstraintData, twistA ) );

		if ( motorA )
			nif->set<Vector4>( iConstraintData, motorA, Vector4( twist.crossProduct3( axis ) ) );

		axis = FloatVector4( r2 * ( r1 * Vector3( axis ) ) );
		nif->set<Vector4>( iConstraintData, axisB, Vector4( axis ) );

		twist = FloatVector4( r2 * ( r1 * Vector3( twist ) ) );
		nif->set<Vector4>( iConstraintData, twistB, Vector4( twist ) );

		if ( motorB )
			nif->set<Vector4>( iConstraintData, motorB, Vector4( twist.crossProduct3( axis ) ) );

		if ( twistA2 && twistB2 ) {
			twist = FloatVector4( r2 * ( r1 * Vector3( nif->get<Vector4>( iConstraintData, twistA2 ) ) ) );
			nif->set<Vector4>( iConstraintData, twistB2, Vector4( twist ) );
		}

		return index;
	}
};

REGISTER_SPELL( spConstraintHelper )

//! Calculates Havok spring lengths
class spStiffSpringHelper final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Calculate Spring Length" ); }
	QString page() const override final { return Spell::tr( "Havok" ); }

	bool isApplicable( const NifModel * nif, const QModelIndex & idx ) override final
	{
		return nif && nif->isNiBlock( nif->getBlockIndex( idx ), "bhkStiffSpringConstraint" );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & idx ) override final
	{
		QModelIndex iConstraint = nif->getBlockIndex( idx );
		QModelIndex iSpring = nif->getIndex( iConstraint, "Stiff Spring" );
		if ( !iSpring.isValid() )
			iSpring = iConstraint;

		QModelIndex iBodyA = nif->getBlockIndex( nif->getLink( bhkGetEntity( nif, iConstraint, "Entity A" ) ), "bhkRigidBody" );
		QModelIndex iBodyB = nif->getBlockIndex( nif->getLink( bhkGetEntity( nif, iConstraint, "Entity B" ) ), "bhkRigidBody" );

		if ( !iBodyA.isValid() || !iBodyB.isValid() ) {
			Message::warning( nullptr, Spell::tr( "Couldn't find the bodies for this constraint" ) );
			return idx;
		}

		Transform transA = bhkBodyTrans( nif, iBodyA );
		Transform transB = bhkBodyTrans( nif, iBodyB );

		Vector3 pivotA( nif->get<Vector4>( iSpring, "Pivot A" ) );
		Vector3 pivotB( nif->get<Vector4>( iSpring, "Pivot B" ) );

		float length = ( transA * pivotA - transB * pivotB ).length();

		nif->set<float>( iSpring, "Length", length );

		return nif->getIndex( iSpring, "Length" );
	}
};

REGISTER_SPELL( spStiffSpringHelper )

//! Packs Havok strips
class spPackHavokStrips final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Pack Strips" ); }
	QString page() const override final { return Spell::tr( "Havok" ); }

	bool isApplicable( const NifModel * nif, const QModelIndex & idx ) override final
	{
		return nif->isNiBlock( idx, "bhkNiTriStripsShape" );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & iBlock ) override final
	{
		QPersistentModelIndex iShape( iBlock );

		QVector<Vector3> vertices;
		QVector<Triangle> triangles;
		QVector<Vector3> normals;

		for ( const auto lData : nif->getLinkArray( iShape, "Strips Data" ) ) {
			QModelIndex iData = nif->getBlockIndex( lData, "NiTriStripsData" );

			if ( iData.isValid() ) {
				QVector<Vector3> vrts = nif->getArray<Vector3>( iData, "Vertices" );
				QVector<Triangle> tris;
				QVector<Vector3> nrms;

				QModelIndex iPoints = nif->getIndex( iData, "Points" );

				for ( int x = 0; x < nif->rowCount( iPoints ); x++ ) {
					tris += triangulate( nif->getArray<quint16>( nif->getIndex( iPoints, x ) ) );
				}

				QMutableVectorIterator<Triangle> it( tris );

				while ( it.hasNext() ) {
					Triangle & tri = it.next();

					Vector3 a = vrts.value( tri[0] );
					Vector3 b = vrts.value( tri[1] );
					Vector3 c = vrts.value( tri[2] );

					nrms << Vector3::crossproduct( b - a, c - a ).normalize();

					tri[0] += vertices.count();
					tri[1] += vertices.count();
					tri[2] += vertices.count();
				}

				float scale = ( nif->getBSVersion() < 47 ? 0.142875f : 0.0142875f );
				for ( const Vector3& v : vrts ) {
					vertices += v * scale;
				}
				triangles += tris;
				normals += nrms;
			}
		}

		if ( vertices.isEmpty() || triangles.isEmpty() ) {
			Message::warning( nullptr, Spell::tr( "No mesh data was found." ) );
			return iShape;
		}

		QPersistentModelIndex iPackedShape = nif->insertNiBlock( "bhkPackedNiTriStripsShape", nif->getBlockNumber( iShape ) );

		if ( nif->getVersionNumber() <= 0x14000005 ) {	// until 20.0.0.5
			nif->set<int>( iPackedShape, "Num Sub Shapes", 1 );
			QModelIndex iSubShapes = nif->getIndex( iPackedShape, "Sub Shapes" );
			nif->updateArraySize( iSubShapes );
			QModelIndex iSubShape = nif->getIndex( iSubShapes, 0 );
			nif->set<int>( nif->getIndex( iSubShape, "Havok Filter" ), "Layer", 1 );
			nif->set<int>( iSubShape, "Num Vertices", vertices.count() );
			nif->set<int>( iSubShape, "Material", nif->get<int>( iShape, "Material" ) );
		}
		nif->set<Vector4>( iPackedShape, "Scale", FloatVector4( 1.0f ) );
		nif->set<Vector4>( iPackedShape, "Scale Copy", FloatVector4( 1.0f ) );

		QModelIndex iPackedData = nif->insertNiBlock( "hkPackedNiTriStripsData", nif->getBlockNumber( iPackedShape ) );
		nif->setLink( iPackedShape, "Data", nif->getBlockNumber( iPackedData ) );

		nif->set<int>( iPackedData, "Num Triangles", triangles.count() );
		QModelIndex iTriangles = nif->getIndex( iPackedData, "Triangles" );
		nif->updateArraySize( iTriangles );

		for ( int t = 0; t < triangles.size(); t++ ) {
			nif->set<Triangle>( nif->getIndex( iTriangles, t ), "Triangle", triangles[ t ] );
			if ( nif->getVersionNumber() <= 0x14000005 )
				nif->set<Vector3>( nif->getIndex( iTriangles, t ), "Normal", normals.value( t ) );
		}

		nif->set<int>( iPackedData, "Num Vertices", vertices.count() );
		QModelIndex iVertices = nif->getIndex( iPackedData, "Vertices" );
		nif->updateArraySize( iVertices );
		nif->setArray<Vector3>( iVertices, vertices );

		QMap<qint32, qint32> lnkmap;
		lnkmap.insert( nif->getBlockNumber( iShape ), nif->getBlockNumber( iPackedShape ) );
		nif->mapLinks( lnkmap );

		// *** THIS SOMETIMES CRASHES NIFSKOPE        ***
		// *** UNCOMMENT WHEN BRANCH REMOVER IS FIXED ***
		// See issue #2508255
		spRemoveBranch BranchRemover;
		BranchRemover.castIfApplicable( nif, iShape );

		return iPackedShape;
	}
};

REGISTER_SPELL( spPackHavokStrips )

//! Converts bhkListShape to bhkConvexListShape for FO3
class spConvertListShape final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Convert to bhkConvexListShape" ); }
	QString page() const override final { return Spell::tr( "Havok" ); }

	bool isApplicable( const NifModel * nif, const QModelIndex & idx ) override final
	{
		return nif->isNiBlock( idx, "bhkListShape" );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & iBlock ) override final
	{
		QPersistentModelIndex iShape( iBlock );
		QPersistentModelIndex iRigidBody = nif->getBlockIndex( nif->getParent( iShape ) );
		if ( !iRigidBody.isValid() )
			return {};

		auto iCLS = nif->insertNiBlock( "bhkConvexListShape" );

		nif->set<uint>( iCLS, "Num Sub Shapes", nif->get<uint>( iShape, "Num Sub Shapes" ) );
		nif->set<uint>( iCLS, "Material", nif->get<uint>( iShape, "Material" ) );
		nif->updateArraySize( iCLS, "Sub Shapes" );

		nif->setLinkArray( iCLS, "Sub Shapes", nif->getLinkArray( iShape, "Sub Shapes" ) );
		nif->setLinkArray( iShape, "Sub Shapes", {} );
		nif->removeNiBlock( nif->getBlockNumber( iShape ) );

		nif->setLink( iRigidBody, "Shape", nif->getBlockNumber( iCLS ) );

		return iCLS;
	}
};

REGISTER_SPELL( spConvertListShape )

//! Converts bhkConvexListShape to bhkListShape for FNV
class spConvertConvexListShape final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Convert to bhkListShape" ); }
	QString page() const override final { return Spell::tr( "Havok" ); }

	bool isApplicable( const NifModel * nif, const QModelIndex & idx ) override final
	{
		return nif->isNiBlock( idx, "bhkConvexListShape" );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & iBlock ) override final
	{
		QPersistentModelIndex iShape( iBlock );
		QPersistentModelIndex iRigidBody = nif->getBlockIndex( nif->getParent( iShape ) );
		if ( !iRigidBody.isValid() )
			return {};

		auto iLS = nif->insertNiBlock( "bhkListShape" );

		nif->set<uint>( iLS, "Num Sub Shapes", nif->get<uint>( iShape, "Num Sub Shapes" ) );
		nif->set<uint>( iLS, "Num Filters", nif->get<uint>( iShape, "Num Sub Shapes" ) );
		nif->set<uint>( iLS, "Material", nif->get<uint>( iShape, "Material" ) );
		nif->updateArraySize( iLS, "Sub Shapes" );
		nif->updateArraySize( iLS, "Filters" );

		nif->setLinkArray( iLS, "Sub Shapes", nif->getLinkArray( iShape, "Sub Shapes" ) );
		nif->setLinkArray( iShape, "Sub Shapes", {} );
		nif->removeNiBlock( nif->getBlockNumber( iShape ) );

		nif->setLink( iRigidBody, "Shape", nif->getBlockNumber( iLS ) );

		return iLS;
	}
};

REGISTER_SPELL( spConvertConvexListShape )
