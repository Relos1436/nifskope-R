/***** BEGIN LICENSE BLOCK *****

BSD License

Copyright (c) 2005-2015, NIF File Format Library and Tools
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:
1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.
3. The name of the NIF File Format Library and Tools project may not be
   used to endorse or promote products derived from this software
   without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

***** END LICENCE BLOCK *****/

#include "glview.h"
#include "acplog.h"

#include "message.h"
#include "nifskope.h"
#include "gl/renderer.h"
#include "gl/glshape.h"
#include "gl/gltex.h"
#include "model/nifmodel.h"
#include "ui/settingsdialog.h"
#include "ui/widgets/fileselect.h"
#include "fp32vec4.hpp"
#include "ui/widgets/filebrowser.h"
#include "qt5compat.hpp"

#include <QApplication>
#include <QActionGroup>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDebug>
#include <QDialog>
#include <QDir>
#include <QGroupBox>
#include <QImageWriter>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QAbstractSpinBox>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QCursor>
#include <QPainter>
#include <QPixmap>
#include <QMultiHash>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSpinBox>
#include <QSurface>
#include <QTimer>
#include <QToolBar>
#include <QWindow>

#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QOpenGLFramebufferObject>

#include <cstdio>

//! ACP: how long a region-select hint stays in the corner of the view.
//! Declared here because both paintGL, which draws it, and setRegionHint,
//! which times the repaint that takes it away, are measured against it.
static const qint64	regionHintTimeoutMs = 2600;

// The ACP diagnostic log (NIFSKOPE_ACP_LOG) now lives in src/acplog.h, so that
// the collision spells can write to the same file as the nudge.

// NOTE: The FPS define is a frame limiter,
//	NOT the guaranteed FPS in the viewport.
//	Also the QTimer is integer milliseconds
//	so 60 will give you 1000/60 = 16, not 16.666
//	therefore it's really 62.5FPS
#define FPS 144

#define ZOOM_MIN 1.0
#define ZOOM_MAX 1000.0

#define DEBUG_FRAME_TIME 0

//! @file glview.cpp GLView implementation


const Vector3 GLView::viewRotations[6] = {
	{ 0.0f, 0.0f, 0.0f },		// Top
	{ 180.0f, 0.0f, 0.0f },		// Bottom
	{ -90.0f, 0.0f, -90.0f },	// Left
	{ -90.0f, 0.0f, 90.0f },	// Right
	{ -90.0f, 0.0f, 180.0f },	// Front
	{ -90.0f, 0.0f, 0.0f }		// Back
};

GLView::GLView( QWindow * p )
	: QOpenGLWindow( QOpenGLWindow::NoPartialUpdate, p )
{
	QSettings settings;
	int	aa = settings.value( "Settings/Render/General/Msaa Samples", 2 ).toInt();
	aa = std::clamp< int >( aa, 0, 4 );

	QSurfaceFormat	fmt;

	// OpenGL version (4.1 or 4.2, core profile)
	fmt.setRenderableType( QSurfaceFormat::OpenGL );
	fmt.setMajorVersion( 4 );
#ifdef Q_OS_MACOS
	fmt.setMinorVersion( 1 );
#else
	fmt.setMinorVersion( 2 );
#endif
	fmt.setProfile( QSurfaceFormat::CoreProfile );
	fmt.setOption( QSurfaceFormat::DeprecatedFunctions, false );

	// V-Sync
	fmt.setSwapInterval( DEBUG_FRAME_TIME ? 0 : 1 );
	fmt.setSwapBehavior( QSurfaceFormat::DoubleBuffer );

	fmt.setDepthBufferSize( 24 );
	fmt.setStencilBufferSize( 8 );
	fmt.setSamples( 1 << aa );

	setFormat( fmt );

	view = ViewDefault;
	debugMode = DbgNone;
	perspectiveMode = true;
	contextMenuShiftModifier = false;
	animState = AnimEnabled;

	Zoom = 1.0;

	doCenter  = false;
	doCompile = 0;

	model = nullptr;

	time = 0.0f;
	Dist = 128.0f;
	lastTime = std::chrono::steady_clock::now();

	textures = new TexCache( this );

	updateSettings();
	view = cfg.startupDirection;
	if ( int i = int( view ) - int( ViewTop ); i >= 0 && i <= 5 )
		Rot = viewRotations[i];

	scene = new Scene( textures );
	connect( textures, &TexCache::sigRefresh, this, static_cast<void (GLView::*)()>(&GLView::update) );
	connect( scene, &Scene::sceneUpdated, this, static_cast<void (GLView::*)()>(&GLView::update) );

	timer = new QTimer( this );
	timer->setInterval( 1000 / FPS );
	timer->start();
	connect( timer, &QTimer::timeout, this, &GLView::advanceGears );

	lightVisTimeout = 1500;
	lightVisTimer = new QTimer( this );
	lightVisTimer->setSingleShot( true );
	connect( lightVisTimer, &QTimer::timeout, [this]() { setVisMode( Scene::VisLightPos, false ); update(); } );

	connect( NifSkope::getOptions(), &SettingsDialog::flush3D, textures, &TexCache::flush );
	connect( NifSkope::getOptions(), &SettingsDialog::update3D, this, &GLView::update3D );

	setMinimumSize( QSize( 50, 50 ) );
}

GLView::~GLView()
{
	auto	prvContext = pushGLContext();

	flush();
	delete textures;
	delete scene;

	popGLContext( prvContext );
}

QWidget * GLView::createWindowContainer( QWidget * parent )
{
	graphicsView = QWidget::createWindowContainer( this, parent );
	graphicsView->setContextMenuPolicy( Qt::PreventContextMenu );
	graphicsView->setFocusPolicy( Qt::ClickFocus );
	graphicsView->setAcceptDrops( true );
	graphicsView->setMinimumSize( QSize( 50, 50 ) );

	graphicsView->installEventFilter( parent );
	installEventFilter( graphicsView );

	// ACP: watch keys application-wide.  The collision nudge has to work while
	// the Block List has focus, and that is the normal case -- you select the
	// block there, and the tree would otherwise eat the arrow keys to move its
	// own selection.
	qApp->installEventFilter( this );

	return graphicsView;
}

float	GLView::Settings::vertexPointSize = 5.0f;
float	GLView::Settings::tbnPointSize = 7.0f;
float	GLView::Settings::vertexSelectPointSize = 8.5f;
float	GLView::Settings::vertexPointSizeSelected = 10.0f;
float	GLView::Settings::lineWidthAxes = 2.0f;
float	GLView::Settings::lineWidthWireframe = 1.6f;
float	GLView::Settings::lineWidthHighlight = 2.5f;
float	GLView::Settings::lineWidthGrid = 1.4f;
float	GLView::Settings::lineWidthSelect = 5.0f;
float	GLView::Settings::zoomInScale = 0.95f;
float	GLView::Settings::zoomOutScale = 1.0f / 0.95f;

void GLView::updateSettings()
{
	QSettings settings;
	settings.beginGroup( "Settings/Render" );

	cfg.background = Color4( settings.value( "Colors/Background", QColor( 46, 46, 46 ) ).value<QColor>() );
	cfg.fov = settings.value( "General/Camera/Field Of View" ).toFloat();
	cfg.moveSpd = settings.value( "General/Camera/Movement Speed" ).toFloat();
	cfg.rotSpd = settings.value( "General/Camera/Rotation Speed" ).toFloat();
	cfg.upAxis = UpAxis(settings.value( "General/Up Axis", ZAxis ).toInt());
	int	z = settings.value( "General/Camera/Startup Direction", 1 ).toInt();
	static const ViewState	startupDirections[6] = {
		ViewLeft, ViewFront, ViewTop, ViewRight, ViewBack, ViewBottom
	};
	cfg.startupDirection = startupDirections[std::clamp< int >( z, 0, 5 )];
	z = settings.value( "General/Camera/Mwheel Zoom Speed", 8 ).toInt();
	z = std::clamp< int >( z, 0, 16 );

	settings.endGroup();

	if ( scene )
		scene->updateSettings( settings );

	// TODO: make these configurable via the UI
	double	p = devicePixelRatioF();
	Settings::vertexPointSize = float( p * 5.0 );
	Settings::tbnPointSize = float( p * 7.0 );
	Settings::vertexSelectPointSize = float( p * 8.5 );
	Settings::vertexPointSizeSelected = float( p * 10.0 );
	Settings::lineWidthAxes = float( p * 2.0 );
	Settings::lineWidthWireframe = float( p * 1.6 );
	Settings::lineWidthHighlight = float( p * 2.5 );
	Settings::lineWidthGrid = float( p * 1.4 );
	Settings::lineWidthSelect = float( p * 5.0 );

	double	tmp = std::pow( 0.95, std::sqrt( double(1 << z) * (1.0 / 256.0) ) );
	Settings::zoomInScale = float( tmp );
	Settings::zoomOutScale = float( 1.0 / tmp );
}

void GLView::update3D()
{
	updateSettings();
	auto	prvContext = pushGLContext();
	glClearColor( cfg.background.red(), cfg.background.green(), cfg.background.blue(), cfg.background.alpha() );
	popGLContext( prvContext );
	update();
}

static bool envMapFileListFilterFunction( void * p, const std::string_view & s )
{
	(void) p;
	if ( !s.starts_with("textures/") )
		return false;
	if ( !(s.ends_with(".dds") || s.ends_with(".hdr")) )
		return false;
	return ( s.find("/cubemaps/") != std::string_view::npos );
}

bool GLView::selectPBRCubeMapForGame( quint32 bsVersion )
{
	if ( bsVersion < 151 )
		return false;
	bool	isStarfield = ( bsVersion >= 170 );
	Game::GameMode	game = ( !isStarfield ? Game::FALLOUT_76 : Game::STARFIELD );
	QString	cfgPath( !isStarfield ? "Settings/Render/General/Cube Map Path FO 76" : "Settings/Render/General/Cube Map Path STF" );

	std::set< std::string_view >	fileSet;
	Game::GameManager::list_files( fileSet, game, &envMapFileListFilterFunction );
	QSettings	settings;
	std::string	prvPath( settings.value( cfgPath ).toString().toStdString() );
	if ( !prvPath.empty() && fileSet.find( prvPath ) == fileSet.end() )
		prvPath.clear();

	FileBrowserWidget	fileBrowser( 640, 480, "Select Default Environment Map", fileSet, prvPath,
										&( Game::GameManager::getGameResources( game ) ) );
	const std::string_view *	newPath = nullptr;
	if ( fileBrowser.exec() == QDialog::Accepted )
		newPath = fileBrowser.getItemSelected();
	if ( !newPath || newPath->empty() )
		return false;

	if ( NifSkope::getOptions() )
		NifSkope::getOptions()->apply();
	settings.setValue( cfgPath, QString::fromLatin1( newPath->data(), qsizetype(newPath->length()) ) );
	if ( NifSkope::getOptions() )
		emit NifSkope::getOptions()->loadSettings();

	return true;
}

void GLView::selectPBRCubeMap()
{
	if ( model && selectPBRCubeMapForGame( model->getBSVersion() ) ) {
		if ( scene && scene->renderer ) {
			scene->renderer->updateSettings();
			updateScene();
		}
	}
}

Color4 GLView::clearColor() const
{
	return cfg.background;
}


/*
 * Scene
 */

Scene * GLView::getScene()
{
	return scene;
}

void GLView::updateScene()
{
	scene->update( model, QModelIndex() );
	update();
}

void GLView::updateAnimationState( bool checked )
{
	QAction * action = qobject_cast<QAction *>(sender());
	if ( action ) {
		auto opt = AnimationState( action->data().toInt() );

		if ( checked )
			animState |= opt;
		else
			animState &= ~opt;

		scene->animate = (animState & AnimEnabled);
		lastTime = std::chrono::steady_clock::now();

		update();
	}
}


/*
 *  OpenGL
 */

void GLView::initializeGL()
{
	auto	cx = context();
	// Obtain a functions object and resolve all entry points
	auto	glFuncs = cx->functions();
	if ( !glFuncs ) {
		QMessageBox::critical( nullptr, "NifSkope error", tr( "Could not obtain OpenGL functions" ) );
		std::exit( 1 );
	}
	glFuncs->initializeOpenGLFunctions();
	scene->setOpenGLContext( cx );
	glContext = scene->renderer;
	textures->setOpenGLContext( glContext );
	updateShaders();		// should be called after TexCache is initialized
	glClearColor( cfg.background.red(), cfg.background.green(), cfg.background.blue(), cfg.background.alpha() );

	// Initial viewport values
	//	Made viewport and aspect member variables.
	//	They were being updated every single frame instead of only when resizing.
	//glGetIntegerv( GL_VIEWPORT, viewport );
	aspect = (GLdouble)width() / (GLdouble)height();

	GLenum err;

	// Check for errors
	while ( ( err = glGetError() ) != GL_NO_ERROR )
		qDebug() << tr( "glview.cpp - GL ERROR (init) : " ) << getGLErrorString( int(err) );
}

void GLView::updateShaders()
{
	if ( !isValid() )
		return;
	auto	prvContext = pushGLContext();
	scene->updateShaders();
	popGLContext( prvContext );
	update();
}

void GLView::glProjection( [[maybe_unused]] int x, [[maybe_unused]] int y )
{
	if ( !scene->haveRenderer() )
		return;

	BoundSphere bs = scene->view * scene->bounds();

	if ( scene->hasOption(Scene::ShowAxes) ) {
		bs |= BoundSphere( scene->view * Vector3(), axis );
	}

	float bounds = std::max< float >( bs.radius, 1024.0f * scale() );


	GLdouble nr = std::fabs( bs.center[2] ) - bounds * 1.5;
	GLdouble fr = std::fabs( bs.center[2] ) + bounds * 1.5;

	if ( perspectiveMode || (view == ViewWalk) ) {
		// Perspective View
		if ( nr > fr ) {
			// add: swap them when needed
			std::swap( nr, fr );
		}
		nr = std::max< GLdouble >( nr, scale() );
		// ensure distance
		fr = std::max< GLdouble >( fr, nr + scale() );

		GLdouble h2 = std::tan( ( cfg.fov / Zoom ) / 360 * M_PI ) * nr;
		GLdouble w2 = h2 * aspect;
		scene->renderer->setProjectionMatrix( Matrix4::fromFrustum( -w2, +w2, -h2, +h2, nr, fr ) );
	} else {
		// Orthographic View
		GLdouble h2 = Dist / Zoom;
		GLdouble w2 = h2 * aspect;
		scene->renderer->setProjectionMatrix( Matrix4::fromOrtho( -w2, +w2, -h2, +h2, nr, fr ) );
	}
}


void GLView::paintGL()
{
#if DEBUG_FRAME_TIME
	auto	prvTime = std::chrono::steady_clock::now();
#endif

	updatePending = 0;

	glDisable( GL_FRAMEBUFFER_SRGB );
	glDepthMask( GL_TRUE );

	if ( isDisabled || !scene->haveRenderer() ) [[unlikely]] {
		glClearColor( cfg.background.red(), cfg.background.green(), cfg.background.blue(), cfg.background.alpha() );
		glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
		return;
	}

	// Clear Viewport
	if ( scene->hasVisMode(Scene::VisSilhouette) ) {
		glClearColor( 1.0f, 1.0f, 1.0f, 1.0f );
	}

	bool	clearNeeded = true;
	if ( !perspectiveMode || doCompile ) {
		glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
		clearNeeded = false;
	}

	// Compile the model
	if ( doCompile ) [[unlikely]] {
		if ( doCompile > 1 ) [[unlikely]] {
			doCompile--;
			update();
			return;
		}
		// avoid potential infinite recursion in case a message box is opened while initializing the scene
		isDisabled = true;
		textures->setNifFolder( model->getFolder() );
		scene->make( model );
		scene->transform( Transform(), scene->timeMin() );

		axis = (scene->bounds().radius <= 0) ? 1024.0 * scale() : scene->bounds().radius;

		if ( scene->timeMin() != scene->timeMax() ) {
			if ( time < scene->timeMin() || time > scene->timeMax() )
				time = scene->timeMin();

			emit sequencesUpdated();

		} else if ( scene->timeMax() == 0 ) {
			// No Animations in this NIF
			emit sequencesDisabled( true );
		}
		emit sceneTimeChanged( time, scene->timeMin(), scene->timeMax() );
		isDisabled = false;
		doCompile = 0;
	}

	// Center the model
	if ( doCenter ) {
		setCenter();
		doCenter = false;
	}

	NifSkopeOpenGLContext *	cx = scene->renderer;

	// Transform the scene
	Transform	viewTrans;
	viewTrans.rotation.fromEuler( deg2rad(Rot[0]), deg2rad(Rot[1]), deg2rad(Rot[2]) );
	viewTrans.translation = viewTrans.rotation * Pos;
	if ( cfg.upAxis != ZAxis ) {
		float *	r = &( viewTrans.rotation( 0, 0 ) );
		if ( cfg.upAxis == XAxis ) {			// YZX -> XYZ
			FloatVector4::convertVector3( r ).shuffleValues( 0xD2 ).convertToVector3( r );
			FloatVector4::convertVector3( r + 3 ).shuffleValues( 0xD2 ).convertToVector3( r + 3 );
			FloatVector4::convertVector3( r + 6 ).shuffleValues( 0xD2 ).convertToVector3( r + 6 );
		} else if ( cfg.upAxis == YAxis ) {		// ZXY -> XYZ
			FloatVector4::convertVector3( r ).shuffleValues( 0xC9 ).convertToVector3( r );
			FloatVector4::convertVector3( r + 3 ).shuffleValues( 0xC9 ).convertToVector3( r + 3 );
			FloatVector4::convertVector3( r + 6 ).shuffleValues( 0xC9 ).convertToVector3( r + 6 );
		}
	}

	if ( view != ViewWalk )
		viewTrans.translation[2] -= Dist * 2;

	scene->transform( viewTrans, time );

	// Setup projection mode
	glProjection();

	cx->setViewTransform( scene->view, int( cfg.upAxis ), envMapRotation );
	auto &	globalUniforms = *( cx->globalUniforms );
	globalUniforms.toneMapScale = toneMapping;
	globalUniforms.brightnessScale = brightnessScale;
	globalUniforms.glowScale = ( scene->hasOption(Scene::DoGlow) ? glowScale : 0.0f );
	FloatVector4	mat_amb( 0.0f );
	FloatVector4	mat_diff( 0.0f );
	FloatVector4	lightDir( 0.0f, 0.0f, 1.0f, 0.0f );
	bool	drawLightPos = false;

	if ( scene->hasVisMode(Scene::VisSilhouette) ) {
		globalUniforms.brightnessScale = 0.0f;

	} else if ( scene->hasOption(Scene::DoLighting) ) {
		// Setup light

		if ( !frontalLight ) {
			Matrix m;
			m.fromEuler( deg2rad( declination ), 0.0f, deg2rad( planarAngle ) );
			lightDir = FloatVector4::convertVector3( m.data() + 6 );
			if ( cfg.upAxis == XAxis )
				lightDir.shuffleValues( 0xD2 );
			else if ( cfg.upAxis == YAxis )
				lightDir.shuffleValues( 0xC9 );
			globalUniforms.lightSourcePosition[0] = globalUniforms.viewMatrix[0] * lightDir[0];
			globalUniforms.lightSourcePosition[0] += globalUniforms.viewMatrix[1] * lightDir[1];
			globalUniforms.lightSourcePosition[0] += globalUniforms.viewMatrix[2] * lightDir[2];

			drawLightPos = scene->hasVisMode( Scene::VisLightPos );
		} else {
			globalUniforms.lightSourcePosition[0] = FloatVector4( 0.0f, 0.0f, 1.0f, 0.0f );
		}

		mat_amb = FloatVector4( ambient );

		//                       red 0 to 1   green 0 to 1  blue -1 to 0  green -1 to 0
		const FloatVector4	a6(  2.22062011f,  0.74144780f,  1.54254896f,  5.04086054f );
		const FloatVector4	a5( -8.61531450f, -2.99683819f,  1.07328175f, 15.77713878f );
		const FloatVector4	a4( 14.04554747f,  5.24041808f, -4.19602456f, 17.63027420f );
		const FloatVector4	a3(-12.84139010f, -5.38996620f, -4.89534064f,  7.70809183f );
		const FloatVector4	a2(  7.50629512f,  3.76745881f,  0.83151672f,  1.09740388f );
		const FloatVector4	a1( -2.98006874f, -1.86500227f,  3.00010002f,  1.26401749f );
		const FloatVector4	a0( 1.0f );
		FloatVector4	c( lightColor );
		c = ( ( ( ( (c * a6 + a5) * c + a4 ) * c + a3 ) * c + a2 ) * c + a1 ) * c + a0;
		c = ( lightColor < 0.0f ? c.shuffleValues( 0x2C ) : c.shuffleValues( 0xF4 ) );
		mat_diff = c.maxValues( FloatVector4(0.0f) ).minValues( FloatVector4(1.0f) ) * brightnessL;

	} else {
		mat_amb = FloatVector4( 7.0f );
		mat_diff = FloatVector4( 0.0f );
	}

	globalUniforms.lightSourceAmbient = mat_amb;
	globalUniforms.lightSourceDiffuse[0] = mat_diff;
	globalUniforms.glowScaleSRGB = float( std::sqrt( globalUniforms.glowScale ) );
	globalUniforms.doSkinning = std::int32_t( scene->hasOption(Scene::DoSkinning) );
	globalUniforms.sceneOptions = std::int32_t( scene->options );
	cx->setGlobalUniforms();

	cx->setDefaultVertexAttribs( Scene::defaultAttrMask, Scene::defaultVertexAttrs );

	if ( scene->hasOption(Scene::DoMultisampling) )
		glEnable( GL_MULTISAMPLE );

	if ( perspectiveMode ) {
		bool	colorBufCleared = scene->renderer->drawSkyBox( scene );
		if ( clearNeeded ) {
			glClear( colorBufCleared ? GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT
										: GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
		}
	}

	if ( drawLightPos ) {
		glEnable( GL_DEPTH_TEST );
		glDepthMask( GL_TRUE );
		glDepthFunc( GL_LESS );

		// Scale the distance a bit
		float	s = scale() * 64.0f;
		float	l = axis + s;
		l = (l < s * 2.0f) ? axis * 1.5f : l;
		l = (l > s * 32.0f) ? axis * 0.66f : l;
		l = (l > s * 16.0f) ? axis * 0.75f : l;
		lightDir = lightDir * l;

		scene->setGLColor( FloatVector4( 1.0f ) );
		scene->setGLLineWidth( Settings::lineWidthAxes * 0.5f );
		scene->loadModelViewMatrix( viewTrans );
		scene->drawDashLine( Vector3(), Vector3( lightDir ), 30 );
		scene->drawSphereSimple( Vector3( lightDir ), axis / 10.0f, 72, 6 );
	}

#ifndef QT_NO_DEBUG
	if ( debugMode == DbgBounds ) {
		// Debug scene bounds
		glEnable( GL_DEPTH_TEST );
		glDepthMask( GL_TRUE );
		glDepthFunc( GL_LESS );
		BoundSphere bs = scene->bounds();
		bs |= BoundSphere( Vector3(), axis );
		scene->loadModelViewMatrix( viewTrans );
		scene->setGLColor( 1.0f, 1.0f, 1.0f, 0.25f );
		scene->setGLLineWidth( Settings::lineWidthAxes );
		scene->drawSphereSimple( bs.center, bs.radius, 72, 6 );
	}

	// Color Key debug
	if ( debugMode == DbgColorPicker ) {
		glDisable( GL_MULTISAMPLE );
		glDisable( GL_LINE_SMOOTH );
		glDisable( GL_DITHER );
		glEnable( GL_DEPTH_TEST );
		glDepthFunc( GL_LEQUAL );
		glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT );
		scene->selecting = ( scene->isSelModeVertex() ? 3 : 5 );
	} else {
		scene->selecting = 0;
	}
#endif

	// Draw the model
	glDisable( GL_BLEND );
	scene->draw();

	if ( scene->hasOption(Scene::ShowAxes) ) {
		// Resize viewport to small corner of screen
		int axesSize = int( std::min< double >( 0.1 * pixelWidth, 125.0 * devicePixelRatioF() ) + 0.5 );
		cx->setViewport( 0, 0, axesSize, axesSize );

		// Square frustum
		auto nr = 1.0;
		auto fr = 250.0;
		GLdouble h2 = std::tan( cfg.fov / 360 * M_PI ) * nr;
		GLdouble w2 = h2;
		if ( auto prog = scene->useProgram( "lines.prog" ); prog ) {
			cx->setProjectionMatrix( Matrix4::fromFrustum( -w2, +w2, -h2, +h2, nr, fr ) );
			cx->setGlobalUniforms();
		}

		// Zoom out slightly
		viewTrans.translation = { 0.0f, 0.0f, -150.0f };
		scene->loadModelViewMatrix( viewTrans );

		// Find direction of axes
		const auto & vtr = viewTrans.rotation;
		Vector3 axesDots( vtr( 2, 0 ), vtr( 2, 1 ), vtr( 2, 2 ) );

		scene->drawAxesOverlay( { 0.0f, 0.0f, 0.0f }, 50.0f, axesDots );

		// Restore viewport size
		cx->setViewport( 0, 0, pixelWidth, pixelHeight );
	}

	cx->stopProgram();
	cx->shrinkCache();

	// Check for errors
	GLenum err;
	while ( ( err = glGetError() ) != GL_NO_ERROR )
		qDebug() << tr( "glview.cpp - GL ERROR (paint): " ) << getGLErrorString( int(err) );

	// ACP: how big the painted selection is, in the top right corner, while
	// the mode that makes one is on.  The hull settings are chosen against
	// this number -- it is the generator's input size -- and it was only ever
	// visible after the build, in the summary line, when changing the
	// selection meant painting it again.  Drawn in the same colour as the
	// faces it counts, over a dark outline so it stays legible on a light
	// mesh.
	//
	// QPainter last, after the scene and after stopProgram(): it binds its own
	// program and leaves the context as it finds it only loosely, so nothing
	// of ours may depend on GL state after this point.
	if ( scene && scene->isSelModeRegion() ) {
		FloatVector4	hc( scene->highlightColor );
		QColor	countColor;
		countColor.setRgbF( qreal( hc[0] ), qreal( hc[1] ), qreal( hc[2] ), 1.0 );

		// The second line says why a press did not paint, in the mode's own
		// orange rather than the selection's colour, so it does not read as
		// part of the count above it.
		QList< std::pair< QString, QColor > >	lines;

		qsizetype	nVerts = scene->regionVertexCount();
		if ( nVerts > 0 )
			lines.append( { tr( "%1 verts" ).arg( nVerts ), countColor } );

		if ( !regionHint.isEmpty() ) {
			if ( ( QDateTime::currentMSecsSinceEpoch() - regionHintMs ) < regionHintTimeoutMs )
				lines.append( { regionHint, QColor( 255, 176, 64 ) } );
			else
				regionHint.clear();
		}

		if ( !lines.isEmpty() ) {
			QPainter	p( this );
			p.setRenderHint( QPainter::Antialiasing, true );
			p.setRenderHint( QPainter::TextAntialiasing, true );

			QFont	f( p.font() );
			f.setPointSizeF( std::max( 7.5, f.pointSizeF() * 0.85 ) );
			p.setFont( f );

			const int	margin = 6;
			int	lineH = QFontMetrics( f ).height() + 2;
			int	row = 0;

			for ( const auto & i : lines ) {
				QRect	box( margin, margin + ( row * lineH ),
				             std::max( 0, width() - ( margin * 2 ) ), 64 );
				row++;

				// A one pixel dark halo rather than a filled plate: the text
				// has to be readable over whatever is behind it without
				// hiding any of the mesh it is describing.
				p.setPen( QColor( 0, 0, 0, 190 ) );
				for ( int dy = -1; dy <= 1; dy++ ) {
					for ( int dx = -1; dx <= 1; dx++ ) {
						if ( dx || dy ) {
							p.drawText( box.translated( dx, dy ),
							            Qt::AlignTop | Qt::AlignRight, i.first );
						}
					}
				}
				p.setPen( i.second );
				p.drawText( box, Qt::AlignTop | Qt::AlignRight, i.first );
			}
			p.end();

			// QPainter can leave an error of its own behind; it must not be
			// reported as ours on the next frame.
			while ( glGetError() != GL_NO_ERROR )
				;
		}
	}

#if DEBUG_FRAME_TIME
	glFlush();
	glFinish();

	static float	frameTimes[8] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
	static unsigned int	frameTimeIndex = 0;
	auto	t = std::chrono::steady_clock::now();
	double	dt = double( std::chrono::duration_cast< std::chrono::microseconds >( t - prvTime ).count() ) / 8000.0;
	frameTimes[frameTimeIndex & 7] = float( dt );
	frameTimeIndex++;
	float	avgTime = 0.0f;
	for ( int i = 0; i < 8; i++ )
		avgTime += frameTimes[i];
	std::fprintf( stderr, "Average frame time = %.2f ms\n", avgTime );
#endif

	emit paintUpdate();
}

void GLView::update()
{
	if ( !isExposed() ) {
		QOpenGLWindow::update();
	} else {
		// work around 5 ms delay to update()
		if ( !updatePending )
			QCoreApplication::postEvent( this, new QEvent( QEvent::UpdateRequest ), Qt::HighEventPriority );
		updatePending = 10;
	}
}


void GLView::resizeGL( int width, int height )
{
	pixelWidth = width;
	pixelHeight = height;

	if ( !isValid() )
		return;
	auto	prvContext = pushGLContext();

	aspect = GLdouble(width) / GLdouble(height);
	if ( !scene->renderer ) [[unlikely]]
		glViewport( 0, 0, width, height );
	else
		scene->renderer->setViewport( 0, 0, width, height );

	glDisable( GL_FRAMEBUFFER_SRGB );
	glClearColor( cfg.background.red(), cfg.background.green(), cfg.background.blue(), cfg.background.alpha() );

	popGLContext( prvContext );
}

void GLView::resizeEvent( QResizeEvent * e )
{
	double	p = devicePixelRatioF();
	resizeGL( int( p * e->size().width() + 0.5 ), int( p * e->size().height() + 0.5 ) );
}

void GLView::setFrontalLight( bool frontal )
{
	frontalLight = frontal;
	update();
}

static float convertBrightnessValue( int value )
{
	if ( value < 720 ) {
		// lower half of the slider range: sRGB curve from 0.0 to 1.0
		if ( value < 1 )
			return 0.0f;
		if ( value <= 29 )
			return float(value) / (720.0f * 12.92f);
		return float(std::pow((float(value) + 39.6f) / 759.6f, 2.4f));
	}
	// upper half of the slider range: exponential from 1.0 to 16.0
	if ( value == 720 )
		return 1.0f;
	if ( value >= 1440 )
		return 16.0f;
	return float(std::exp2(float(value - 720) / 180.0f));
}

void GLView::setBrightness( int value )
{
	brightnessScale = convertBrightnessValue( value );
	update();
}

void GLView::setLightLevel( int value )
{
	brightnessL = convertBrightnessValue( value );
	update();
}

void GLView::setLightColor( int value )
{
	lightColor = float( value ) / 720.0f - 1.0f;
	lightColor = lightColor * float( std::sqrt(std::fabs(lightColor)) );
	// color temperature = 6548.04 * exp(lightColor * 2.0401036)
	update();
}

void GLView::setToneMapping( int value )
{
	toneMapping = float( std::pow( 4.22978723f, float( value - 1440 ) / 720.0f ) );
	update();
}

void GLView::setAmbient( int value )
{
	ambient = convertBrightnessValue( value );
	update();
}

void GLView::setEnvMapRotation( int angle )
{
	envMapRotation = float( angle ) * 0.25f;	// Divide by 4 because sliders are -720 <-> 720
	update();
}

void GLView::setGlowScale( int value )
{
	glowScale = convertBrightnessValue( value );
	update();
}

void GLView::setDebugMode( DebugMode mode )
{
	debugMode = mode;
}

void GLView::setVisMode( Scene::VisMode mode, bool checked )
{
	if ( checked ) {
		scene->visMode |= mode;
	} else {
		if ( mode & scene->visMode & Scene::VisSilhouette ) {
			auto	prvContext = pushGLContext();
			glClearColor( cfg.background.red(), cfg.background.green(), cfg.background.blue(), cfg.background.alpha() );
			popGLContext( prvContext );
		}
		scene->visMode &= ~mode;
	}

	update();
}

typedef void (Scene::* DrawFunc)( void );

// ACP: rasterise the scene with colour-key IDs into an offscreen image.  Split
// out of indexAt() unchanged so the region brush can read a whole disc of
// pixels out of one render, rather than re-rendering the scene per sample.
static bool renderSelectionImage(
	Scene * scene, const QList<DrawFunc> & drawFunc, int selectionFlags, QImage & img )
{
	// Color Key O(1) selection
	//	Open GL 3.0 says glRenderMode is deprecated
	//	ATI OpenGL API implementation of GL_SELECT corrupts NifSkope memory
	//
	// Create FBO for sharp edges and no shading.
	// Texturing, blending, dithering, lighting and smooth shading should be disabled.
	// The FBO can be used for the drawing operations to keep the drawing operations invisible to the user.

	auto	context = scene->renderer;
	std::int32_t	viewport[4];
	context->getViewport().convertToInt32( viewport );

	// Create new FBO with multisampling disabled
	QOpenGLFramebufferObjectFormat fboFmt;
	fboFmt.setTextureTarget( GL_TEXTURE_2D );
	fboFmt.setInternalTextureFormat( GL_RGBA8 );
	fboFmt.setAttachment( QOpenGLFramebufferObject::Attachment::CombinedDepthStencil );

	QOpenGLFramebufferObject fbo( viewport[2], viewport[3], fboFmt );
	fbo.bind();

	float	savedClearColor[4];
	glGetFloatv( GL_COLOR_CLEAR_VALUE, savedClearColor );

	glDisable( GL_MULTISAMPLE );
	glDisable( GL_LINE_SMOOTH );
	glDisable( GL_POLYGON_SMOOTH );
	glDisable( GL_BLEND );
	glDisable( GL_DITHER );
	glEnable( GL_DEPTH_TEST );
	glDepthMask( GL_TRUE );
	glDepthFunc( GL_LEQUAL );
	glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
	glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
	glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT );

	context->setGlobalUniforms();
	context->setDefaultVertexAttribs( Scene::defaultAttrMask, Scene::defaultVertexAttrs );

	// Rasterize the scene
	scene->selecting = (unsigned char) selectionFlags;
	for ( DrawFunc df : drawFunc ) {
		(scene->*df)();
	}
	scene->selecting = 0;

	context->stopProgram();
	context->shrinkCache();

	glClearColor( savedClearColor[0], savedClearColor[1], savedClearColor[2], savedClearColor[3] );
	glEnable( GL_DITHER );
	glEnable( GL_MULTISAMPLE );

	fbo.release();

	img = fbo.toImage();
	// disable premultiplied alpha
	img.reinterpretAsFormat( QImage::Format_ARGB32 );

	return !img.isNull();
}

// ACP: one pixel of the ID image, as a block / vertex / triangle number.  -1
// is the background.  Kept separate so both the single pick and the brush
// decode identically.
static inline int decodeSelectionPixel( const QImage & img, int x, int y )
{
	if ( x < 0 || y < 0 || x >= img.width() || y >= img.height() )
		return -1;

	std::uint32_t pixel = std::uint32_t( img.pixel( x, y ) );

	// Convert BGRA to RGBA
	pixel = ( pixel & 0xFF00FF00U ) | ( ( pixel & 0xFFU ) << 16 ) | ( ( pixel >> 16 ) & 0xFFU );

	return getIDFromColorKey( pixel );
}

static int indexAt(
	NifModel * model, Scene * scene, QList<DrawFunc> drawFunc, const QPointF & pos, int & furn, bool shiftModifier )
{
	int	selectionFlags = int( Scene::SelObject );
	if ( scene->isSelModeVertex() )
		selectionFlags |= int( Scene::SelVertex );
	else if ( shiftModifier )
		selectionFlags |= int( Scene::SelTriangle );

	QImage	img;
	if ( !renderSelectionImage( scene, drawFunc, selectionFlags, img ) )
		return -1;

#ifndef QT_NO_DEBUG
	img.save( "fbo.png" );
#endif

	// Decode:
	// R = (id & 0x000000FF) >> 0
	// G = (id & 0x0000FF00) >> 8
	// B = (id & 0x00FF0000) >> 16
	// A = (id & 0xFF000000) >> 24

	QPoint	p( pos.toPoint() );
	int choose = decodeSelectionPixel( img, p.x(), p.y() );

	// Pick BSFurnitureMarker
	if ( choose > 0 && selectionFlags == int( Scene::SelObject ) ) {
		int b = choose & 0x0ffff;
		int p = ( choose >> 16 ) & 0x0ffff;
		auto furnBlock = model->getBlockIndex( b, "BSFurnitureMarker" );

		if ( furnBlock.isValid() && model->getIndex( model->getIndex( furnBlock, "Positions" ), p ).isValid() ) {
			furn = p;
			choose = b;
		}
	}

	//qDebug() << "Key:" << a << " R" << pixel.red() << " G" << pixel.green() << " B" << pixel.blue();
	return choose;
}

QModelIndex GLView::indexAt( const QPointF & pos, bool shiftModifier )
{
	if ( !(model && isValid() && isVisible() && height() && scene->renderer) )
		return QModelIndex();

	QList<DrawFunc> df;

	if ( scene->hasOption(Scene::ShowCollision) )
		df << &Scene::drawHavok;

	if ( scene->hasOption(Scene::ShowNodes) )
		df << &Scene::drawNodes;

	if ( scene->hasOption(Scene::ShowMarkers) )
		df << &Scene::drawFurn;

	df << &Scene::drawShapes;

	auto	prvContext = pushGLContext();

	double	p = devicePixelRatioF();
	int	wp = pixelWidth;
	int	hp = pixelHeight;
	QPointF	posScaled( pos );
	posScaled *= p;
	scene->renderer->setViewport( 0, 0, wp, hp );
	glProjection( int( posScaled.x() + 0.5 ), int( posScaled.y() + 0.5 ) );

	int choose = -1, furn = -1;
	choose = ::indexAt( model, scene, df, posScaled, /*out*/ furn, shiftModifier );

	popGLContext( prvContext );

	QModelIndex chooseIndex;

	if ( scene->isSelModeVertex() ) {
		// Vertex
		int block = ( choose >> 16 ) & 0xFFFF;
		int vert = choose & 0xFFFF;

		auto shape = scene->shapes.value( block );
		if ( shape )
			chooseIndex = shape->vertexAt( vert );
	} else if ( choose >= 0 ) {
		// Block Index
		chooseIndex = model->getBlockIndex( !shiftModifier ? choose : ( choose & 0x7FFF ) );
		if ( shiftModifier ) {
			// Triangle
			if ( auto node = scene->getNode( scene->nifModel, chooseIndex ); node ) {
				if ( auto shape = dynamic_cast< Shape * >( node ); shape ) {
					auto	triangleIndex = shape->triangleAt( int( (unsigned int) choose >> 15 ) );
					if ( triangleIndex.isValid() )
						chooseIndex = triangleIndex;
				}
			}
		} else if ( furn != -1 ) {
			// Furniture Row @ Block Index
			chooseIndex = model->getIndex( model->getIndex( chooseIndex, "Positions" ), furn );
		}
	}

	return chooseIndex;
}

// ACP ======================= region (face) selection =======================
//
// Picking part of a mesh -- a blade, a guard, a grip -- and building one
// collision hull from it, without splitting the mesh.  Nothing here writes to
// the file: the selection is editor state, and the only output is the hull
// that Havok -> Create Convex Shape from Selection inserts.

Shape * GLView::regionTargetShape() const
{
	if ( !model || scene->regionShapeBlock < 0 )
		return nullptr;

	int	b = scene->regionShapeBlock;
	for ( Shape * s : scene->shapes ) {
		if ( s && s->id() == b )
			return s;
	}
	return nullptr;
}

// Does the scene hold any mesh geometry at all?  Used only to tell a scene
// that cannot be picked from one that has nothing in it to pick: the second
// is an ordinary nif, and must not be reported as a fault.
bool GLView::sceneHasGeometry() const
{
	for ( const Shape * s : scene->shapes ) {
		if ( s && !s->triangles.isEmpty() && !s->verts.isEmpty() )
			return true;
	}
	return false;
}

// The brush is drawn as the mouse cursor, which is the only size readout there
// is: the viewport has no text layer to print one in.
void GLView::updateRegionCursor()
{
	int	r = std::clamp( scene->regionBrushRadius, 1, 48 );
	int	d = ( r * 2 ) + 3;

	// The radius is in logical pixels, as the brush itself is, so the pixmap
	// is built at device resolution and told its ratio -- otherwise the circle
	// comes out half size on a HiDPI display and lies about the brush.
	qreal	dpr = devicePixelRatioF();
	QPixmap	pm( int( d * dpr + 0.5 ), int( d * dpr + 0.5 ) );
	pm.setDevicePixelRatio( dpr );
	pm.fill( Qt::transparent );
	{
		QPainter	p( &pm );
		p.setRenderHint( QPainter::Antialiasing, true );
		QPointF	c( d * 0.5, d * 0.5 );
		// Dark under light, so the circle stays visible on any background.
		p.setPen( QPen( QColor( 0, 0, 0, 170 ), 3.0 ) );
		p.drawEllipse( c, qreal( r ), qreal( r ) );
		p.setPen( QPen( QColor( 255, 255, 255, 235 ), 1.0 ) );
		p.drawEllipse( c, qreal( r ), qreal( r ) );
		p.drawLine( QPointF( c.x() - 2.0, c.y() ), QPointF( c.x() + 2.0, c.y() ) );
		p.drawLine( QPointF( c.x(), c.y() - 2.0 ), QPointF( c.x(), c.y() + 2.0 ) );
	}

	setCursor( QCursor( pm, r + 1, r + 1 ) );
	regionCursorRadius = scene->regionBrushRadius;
}

void GLView::regionBrush( const QPointF & pos1, const QPointF & pos2, bool erase )
{
	if ( !( model && scene->isSelModeRegion() && isValid() && isVisible() && scene->renderer ) )
		return;

	// Meshes only.  Rendering collision or node markers into the ID image
	// would let the collision shape already on the weapon occlude the mesh
	// being painted, which is exactly the mesh you are trying to pick.
	QList<DrawFunc>	df;
	df << &Scene::drawShapes;

	QImage	img;
	bool	ok = false;
	{
		auto	prvContext = pushGLContext();
		scene->renderer->setViewport( 0, 0, pixelWidth, pixelHeight );
		glProjection();
		ok = renderSelectionImage( scene, df, int( Scene::SelObject ) | int( Scene::SelTriangle ), img );
		popGLContext( prvContext );
	}
	if ( !ok )
		return;

	double	p = devicePixelRatioF();
	int	radius = std::max( 1, int( ( double( scene->regionBrushRadius ) * p ) + 0.5 ) );
	int	r2 = radius * radius;

	// One render, several discs along the stroke: sampling only the end points
	// would leave gaps in a fast drag, and re-rendering per sample would make
	// the brush crawl.  The camera cannot move mid-stroke, so one snapshot of
	// the ID image is good for the whole segment.
	QPointF	a( pos1.x() * p, pos1.y() * p );
	QPointF	b( pos2.x() * p, pos2.y() * p );
	double	dist = std::hypot( b.x() - a.x(), b.y() - a.y() );
	int	steps = 1 + int( dist / std::max( 1.0, double( radius ) * 0.5 ) );
	steps = std::min( steps, 64 );

	int	targetBlock = scene->regionShapeBlock;
	Shape *	target = regionTargetShape();
	bool	changed = false;

	// Faces are counted first and taken afterwards, so a face that only
	// catches the very edge of the brush -- a sliver one or two pixels wide,
	// which at a glancing angle can belong to a section nowhere near the one
	// being painted -- is not taken along with the face under the cursor.
	QHash< quint32, int >	hits;

	for ( int i = 0; i < steps; i++ ) {
		double	f = ( steps > 1 ? double( i ) / double( steps - 1 ) : 0.0 );
		int	cx = int( a.x() + ( ( b.x() - a.x() ) * f ) + 0.5 );
		int	cy = int( a.y() + ( ( b.y() - a.y() ) * f ) + 0.5 );

		for ( int y = -radius; y <= radius; y++ ) {
			for ( int x = -radius; x <= radius; x++ ) {
				if ( ( ( x * x ) + ( y * y ) ) > r2 )
					continue;

				int	id = decodeSelectionPixel( img, cx + x, cy + y );
				if ( id < 0 )
					continue;

				// Triangle colour key: block number in the low 15 bits, the
				// primitive ID above it, as selection.frag writes it.
				int	blockNum = id & 0x7FFF;
				quint32	tri = quint32( (unsigned int) id >> 15 );

				if ( targetBlock < 0 ) {
					// The first face painted decides which shape the
					// selection belongs to: one hull comes from one shape.
					QModelIndex	iShape = model->getBlockIndex( blockNum );
					if ( !iShape.isValid() )
						continue;
					scene->regionShape = iShape;
					scene->regionShapeBlock = blockNum;
					scene->regionNif = model;
					targetBlock = blockNum;
					target = regionTargetShape();
					if ( !target ) {
						scene->clearRegionSelection();
						targetBlock = -1;
						continue;
					}
					// Remembered so an edit that changes the triangle count
					// can drop the selection instead of letting the indices
					// quietly come to mean other faces.
					scene->regionTriCount = target->triangles.size();
				} else if ( blockNum != targetBlock ) {
					continue;
				}

				if ( !target || qsizetype( tri ) >= target->triangles.size() )
					continue;

				hits[tri] = hits.value( tri, 0 ) + 1;
			}
		}
	}

	// One pixel is enough for a brush small enough to be aiming at one face.
	int	minPixels = ( radius >= 4 ? 2 : 1 );

	for ( auto it = hits.constBegin(); it != hits.constEnd(); ++it ) {
		if ( it.value() < minPixels )
			continue;
		quint32	tri = it.key();
		if ( erase ) {
			if ( scene->regionTris.remove( tri ) )
				changed = true;
		} else if ( !scene->regionTris.contains( tri ) ) {
			scene->regionTris.insert( tri );
			changed = true;
		}
	}

	if ( scene->regionTris.isEmpty() )
		scene->clearRegionSelection();

	if ( changed )
		update();
}

// Faces that touch by POSITION, not by vertex index.  A mesh duplicates
// vertices wherever a UV seam or a shading split runs, so two triangles that
// visibly share an edge frequently share no index at all -- growing on indices
// alone stops dead at an invisible seam down the middle of a blade.
static void buildWeldedVertexMap( const QVector< Vector3 > & verts, QVector< int > & rep )
{
	qsizetype	n = verts.size();
	rep.resize( n );
	for ( qsizetype i = 0; i < n; i++ )
		rep[i] = int( i );

	// A NaN coordinate would make the comparator below not a strict weak
	// ordering, which is undefined behaviour in std::sort and does crash.  A
	// vertex that is not finite is simply left welded to itself.
	QVector< int >	order;
	order.reserve( n );
	for ( qsizetype i = 0; i < n; i++ ) {
		const Vector3 &	v = verts.at( i );
		if ( std::isfinite( v[0] ) && std::isfinite( v[1] ) && std::isfinite( v[2] ) )
			order.append( int( i ) );
	}
	n = order.size();
	if ( n < 2 )
		return;

	std::sort( order.begin(), order.end(), [&verts]( int a, int b ) {
		const Vector3 &	u = verts.at( a );
		const Vector3 &	v = verts.at( b );
		if ( u[0] != v[0] )
			return u[0] < v[0];
		if ( u[1] != v[1] )
			return u[1] < v[1];
		return u[2] < v[2];
	} );

	qsizetype	i = 0;
	while ( i < n ) {
		const Vector3 &	v = verts.at( order.at( i ) );
		qsizetype	j = i + 1;
		while ( j < n ) {
			const Vector3 &	w = verts.at( order.at( j ) );
			if ( !( v[0] == w[0] && v[1] == w[1] && v[2] == w[2] ) )
				break;
			j++;
		}
		for ( qsizetype k = i; k < j; k++ )
			rep[ order.at( k ) ] = order.at( i );
		i = j;
	}
}

static inline quint64 weldedEdgeKey( int u, int v )
{
	int	lo = std::min( u, v );
	int	hi = std::max( u, v );
	return ( quint64( quint32( lo ) ) << 32 ) | quint64( quint32( hi ) );
}

static inline Vector3 regionFaceNormal( const QVector< Vector3 > & verts, const Triangle & t )
{
	Vector3	n = Vector3::crossproduct( verts.at( t[1] ) - verts.at( t[0] ),
										verts.at( t[2] ) - verts.at( t[0] ) );
	float	len = n.length();
	if ( len > 0.0f )
		n = n / len;
	return n;
}

void GLView::regionGrow( bool toIsland )
{
	if ( scene->regionTris.isEmpty() )
		return;

	scene->regionTris = regionFlood( scene->regionTris, toIsland );
	update();
}

QSet< quint32 > GLView::regionFlood( const QSet< quint32 > & seeds, bool toIsland ) const
{
	QSet< quint32 >	sel( seeds );

	Shape *	s = regionTargetShape();
	if ( !s || seeds.isEmpty() )
		return sel;

	const QVector< Triangle > &	tris = s->triangles;
	const QVector< Vector3 > &	verts = s->verts;
	if ( tris.isEmpty() || verts.isEmpty() )
		return sel;

	QVector< int >	rep;
	buildWeldedVertexMap( verts, rep );
	qsizetype	nv = rep.size();

	auto	triWelded = [&tris, &rep, nv]( qsizetype i, int * out ) -> bool {
		const Triangle &	t = tris.at( i );
		for ( int e = 0; e < 3; e++ ) {
			qsizetype	v = qsizetype( t[e] );
			if ( v < 0 || v >= nv )
				return false;
			out[e] = rep.at( v );
		}
		return true;
	};

	QMultiHash< quint64, int >	edges;
	edges.reserve( int( tris.size() * 3 ) );
	for ( qsizetype i = 0; i < tris.size(); i++ ) {
		int	a[3];
		if ( !triWelded( i, a ) )
			continue;
		for ( int e = 0; e < 3; e++ )
			edges.insert( weldedEdgeKey( a[e], a[ ( e + 1 ) % 3 ] ), int( i ) );
	}

	// Each face is compared against the face it spread from, so the limit is
	// the fold between neighbours rather than a drift from the seed -- the same
	// behaviour as "select linked flat faces" in a modelling package.
	float	cosLimit = std::cos( scene->regionCreaseAngle * float( M_PI ) / 180.0f );

	QList< int >	queue;
	for ( quint32 t : sel ) {
		if ( qsizetype( t ) < tris.size() )
			queue.append( int( t ) );
	}

	while ( !queue.isEmpty() ) {
		int	i = queue.takeLast();
		int	a[3];
		if ( !triWelded( qsizetype( i ), a ) )
			continue;
		Vector3	ni = regionFaceNormal( verts, tris.at( i ) );

		for ( int e = 0; e < 3; e++ ) {
			quint64	key = weldedEdgeKey( a[e], a[ ( e + 1 ) % 3 ] );
			for ( auto it = edges.constFind( key ); it != edges.constEnd() && it.key() == key; ++it ) {
				int	j = it.value();
				if ( j == i || sel.contains( quint32( j ) ) )
					continue;
				if ( !toIsland ) {
					Vector3	nj = regionFaceNormal( verts, tris.at( j ) );
					if ( Vector3::dotproduct( ni, nj ) < cosLimit )
						continue;
				}
				sel.insert( quint32( j ) );
				queue.append( j );
			}
		}
	}

	return sel;
}

// The one face under the cursor, as a single-pixel pick, and the block it
// belongs to.  Used to decide what a press means: on the mesh it paints, off
// the mesh the left button is the camera's as usual, and a click on a face
// that is already painted drops its whole section.
GLView::RegionPick GLView::regionFaceAt( const QPointF & pos )
{
	RegionPick	r;

	if ( !( model && scene->isSelModeRegion() && isValid() && isVisible() && scene->renderer ) )
		return r;

	QList<DrawFunc>	df;
	df << &Scene::drawShapes;

	QImage	img;
	bool	ok = false;
	{
		auto	prvContext = pushGLContext();
		scene->renderer->setViewport( 0, 0, pixelWidth, pixelHeight );
		glProjection();
		ok = renderSelectionImage( scene, df, int( Scene::SelObject ) | int( Scene::SelTriangle ), img );
		popGLContext( prvContext );
	}
	if ( !ok )
		return r;
	r.rendered = true;

	double	p = devicePixelRatioF();
	int	id = decodeSelectionPixel( img, int( pos.x() * p + 0.5 ), int( pos.y() * p + 0.5 ) );
	if ( id >= 0 ) {
		r.onMesh = true;
		r.anyMesh = true;
		r.blockNum = id & 0x7FFF;
		r.tri = quint32( (unsigned int) id >> 15 );
		return r;
	}

	// Background under the cursor.  Ordinary -- but an ID image with no mesh
	// anywhere in it reads exactly the same at one pixel, and that is the
	// state in which the brush goes dead while the viewport still shows a
	// model and the brush circle is still on the pointer: nothing to paint,
	// no reason given, and the left button silently back to the camera.  A
	// coarse grid tells the two apart for a fraction of the cost of reading
	// every pixel, and is only paid for on a press that did not paint.
	const int	step = 8;
	for ( int y = step / 2; y < img.height() && !r.anyMesh; y += step ) {
		for ( int x = step / 2; x < img.width(); x += step ) {
			if ( decodeSelectionPixel( img, x, y ) >= 0 ) {
				r.anyMesh = true;
				break;
			}
		}
	}

	return r;
}

// ACP: a press in region select that did not paint, explained where it
// happened.  It used to be silent, and the reasons it happens are not
// guessable from the chair: the brush circle is still on the pointer, the
// painted faces are still lit, and the left button just turns the model.
// Worse, every one of them LOOKS like the same bug, so the fix that gets
// found is whatever happened to be tried next -- saving the file and coming
// back.
//
// Written to the log as well as the screen.  The log is the default path, not
// the opt-in verbose one: these are rare, one line each, and they are exactly
// what is wanted after the fact.
void GLView::setRegionHint( const QString & s )
{
	regionHint = s;
	regionHintMs = QDateTime::currentMSecsSinceEpoch();
	acpLog( QStringLiteral( "region press did not paint: " ) + s );
	update();
	// Time itself out: with the mouse put down and nothing moving, no other
	// repaint is coming to take it off the screen.
	QTimer::singleShot( int( regionHintTimeoutMs ) + 100, this, [this]() { update(); } );
}

void GLView::center()
{
	doCenter = true;
	update();
}

void GLView::move( float x, float y, float z )
{
	Pos += Matrix::euler( deg2rad(Rot[0]), deg2rad(Rot[1]), deg2rad(Rot[2]) ).inverted() * Vector3( x, y, z );
	updateViewpoint();
	update();
}

void GLView::rotate( float x, float y, float z )
{
	FloatVector4	tmp( x, y, z, 0.0f );
	tmp += FloatVector4::convertVector3( &(Rot[0]) );
	( tmp - ( tmp / 360.0f ).roundValues() * 360.0f ).convertToVector3( &(Rot[0]) );	// wrap to -180.0 to 180.0
	updateViewpoint();
	update();
}

void GLView::rotateLight( float x, float z )
{
	declination += x;
	planarAngle -= z;
	declination -= float( roundFloat( declination / 360.0f ) ) * 360.0f;		// wrap to -180.0 to 180.0
	planarAngle -= float( roundFloat( planarAngle / 360.0f ) ) * 360.0f;
	lightVisTimer->start( lightVisTimeout );
	setVisMode( Scene::VisLightPos, true );
}

void GLView::setCenter()
{
	Node * node = scene->getNode( model, scene->currentBlock );

	if ( node ) {
		// Center on selected node
		BoundSphere bs = node->bounds();

		if ( bs.radius > 0 ) {
			Dist = bs.radius * 1.2;
		}

		this->setPosition( -bs.center );
	} else {
		// Center on entire mesh
		BoundSphere bs = scene->bounds();

		if ( bs.radius < scale() )
			bs.radius = 1024.0 * scale();

		Dist = bs.radius * 1.2;
		Zoom = 1.0;

		Pos = -bs.center;
	}
}

void GLView::setDistance( float x )
{
	Dist = x;
	update();
}

void GLView::setPosition( float x, float y, float z )
{
	Pos = { x, y, z };
	update();
}

void GLView::setPosition( const Vector3 & v )
{
	Pos = v;
	update();
}

void GLView::setProjection( bool isPersp )
{
	perspectiveMode = isPersp;
	update();
}

void GLView::setRotation( float x, float y, float z )
{
	Rot = { x, y, z };
	update();
}

void GLView::setZoom( float z )
{
	Zoom = std::min< float >( std::max< float >( z, ZOOM_MIN ), ZOOM_MAX );

	update();
}


void GLView::flipOrientation()
{
	ViewState tmp = ViewDefault;

	switch ( view ) {
	case ViewTop:
		tmp = ViewBottom;
		break;
	case ViewBottom:
		tmp = ViewTop;
		break;
	case ViewLeft:
		tmp = ViewRight;
		break;
	case ViewRight:
		tmp = ViewLeft;
		break;
	case ViewFront:
		tmp = ViewBack;
		break;
	case ViewBack:
		tmp = ViewFront;
		break;
	case ViewUser:
	default:
		view = tmp;
		if ( Node * node = scene->getNode( model, scene->currentBlock ); node )
			Pos = node->bounds().center * -2.0f - Pos;
		else
			Pos = scene->bounds().center * -2.0f - Pos;
		Rot[0] = ( Rot[0] < 0.0f ? -180.0f : 180.0f ) - Rot[0];
		Rot[1] *= -1.0f;
		Rot[2] = ( Rot[2] < 0.0f ? 180.0f : -180.0f ) + Rot[2];
		update();
		return;
	}

	setOrientation( tmp, false );
}

void GLView::setOrientation( GLView::ViewState state, bool recenter )
{
	if ( state == view )
		return;

	if ( int i = int( state ) - int( ViewTop ); i >= 0 && i <= 5 ) {
		Rot = viewRotations[i];
		update();
	}

	view = state;

	// Recenter
	if ( recenter )
		center();
}

void GLView::updateViewpoint()
{
	switch ( view ) {
	case ViewTop:
	case ViewBottom:
	case ViewLeft:
	case ViewRight:
	case ViewFront:
	case ViewBack:
	case ViewUser:
		emit viewpointChanged();
		break;
	default:
		break;
	}
}

void GLView::flush()
{
	if ( textures )
		textures->flush();
}


/*
 *  NifModel
 */

void GLView::setNif( NifModel * nif )
{
	if ( model ) {
		// disconnect( model ) may not work with new Qt5 syntax...
		// it says the calls need to remain symmetric to the connect() ones.
		// Otherwise, use QMetaObject::Connection
		disconnect( model );
	}

	model = nif;

	if ( model ) {
		connect( model, &NifModel::dataChanged, this, &GLView::dataChanged );
		connect( model, &NifModel::linksChanged, this, &GLView::modelLinked );
		connect( model, &NifModel::modelReset, this, &GLView::modelChanged );
		// ACP: a model reset is the one unambiguous "this is not the file you
		// painted on any more" -- loading another nif, or an operation drastic
		// enough to rebuild the model from scratch.  Ordinary edits, spells
		// included, do not emit it, which is what lets a painted selection
		// outlive the hull built from it.
		connect( model, &NifModel::modelReset, this, [this]() {
			scene->clearRegionSelection();
		} );
		connect( model, &NifModel::destroyed, this, &GLView::modelDestroyed );
		Dist = ( model->getBSVersion() < 170 ? 1228.8f : 19.2f );
	}

	doCompile = 2;
}

void GLView::setCurrentIndex( const QModelIndex & index )
{
	if ( !( model && index.model() == model ) )
		return;

	scene->currentBlock = model->getBlockIndex( index );
	scene->currentIndex = index.sibling( index.row(), 0 );

	update();
}

QModelIndex parent( QModelIndex ix, QModelIndex xi )
{
	ix = ix.sibling( ix.row(), 0 );
	xi = xi.sibling( xi.row(), 0 );

	while ( ix.isValid() ) {
		QModelIndex x = xi;

		while ( x.isValid() ) {
			if ( ix == x )
				return ix;

			x = x.parent();
		}

		ix = ix.parent();
	}

	return QModelIndex();
}

void GLView::dataChanged( const QModelIndex & idx, const QModelIndex & xdi )
{
	if ( doCompile )
		return;

	if ( model && idx == model->getRootIndex() && xdi == idx ) {
		modelChanged();
		return;
	}

	QModelIndex ix = idx;

	if ( idx == xdi ) {
		if ( idx.column() != 0 )
			ix = idx.sibling( idx.row(), 0 );
	} else {
		ix = ::parent( idx, xdi );
	}

	if ( ix.isValid() ) {
		scene->update( model, idx );
		update();
	} else {
		modelChanged();
	}
}

void GLView::modelChanged()
{
	if ( doCompile )
		return;

	doCompile = 1;
	//doCenter  = true;
	update();
}

void GLView::modelLinked()
{
	if ( doCompile )
		return;

	doCompile = 1; //scene->update( model, QModelIndex() );
	update();
}

void GLView::modelDestroyed()
{
	setNif( nullptr );
}


/*
 * UI
 */

void GLView::setSceneTime( float t )
{
	time = t;
	update();
	emit sceneTimeChanged( time, scene->timeMin(), scene->timeMax() );
}

void GLView::setSceneSequence( const QString & seqname )
{
	// Update UI
	QAction * action = qobject_cast<QAction *>(sender());
	if ( !action ) {
		// Called from self and not UI
		emit sequenceChanged( seqname );
	}

	scene->setSequence( seqname );
	time = scene->timeMin();
	emit sceneTimeChanged( time, scene->timeMin(), scene->timeMax() );
	update();
}

// TODO: Multiple user views, ala Recent Files
void GLView::saveUserView()
{
	QSettings settings;
	settings.beginGroup( "GLView" );
	settings.beginGroup( "User View" );
	settings.setValue( "RotX", Rot[0] );
	settings.setValue( "RotY", Rot[1] );
	settings.setValue( "RotZ", Rot[2] );
	settings.setValue( "PosX", Pos[0] );
	settings.setValue( "PosY", Pos[1] );
	settings.setValue( "PosZ", Pos[2] );
	settings.setValue( "Dist", Dist );
	settings.endGroup();
	settings.endGroup();
}

void GLView::loadUserView()
{
	QSettings settings;
	settings.beginGroup( "GLView" );
	settings.beginGroup( "User View" );
	setRotation( settings.value( "RotX" ).toDouble(), settings.value( "RotY" ).toDouble(), settings.value( "RotZ" ).toDouble() );
	setPosition( settings.value( "PosX" ).toDouble(), settings.value( "PosY" ).toDouble(), settings.value( "PosZ" ).toDouble() );
	setDistance( settings.value( "Dist" ).toDouble() );
	settings.endGroup();
	settings.endGroup();
}

inline bool GLView::kbd( int n ) const
{
	return bool( kbdState & ( 1ULL << n ) );
}

void GLView::advanceGears()
{
	updatePending -= (unsigned char) bool( updatePending );

	std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now();
	float dT = float( std::chrono::duration_cast< std::chrono::microseconds >( t - lastTime ).count() ) * 0.000001f;
	lastTime = t;

	if ( !isVisible() )
		return;

	dT = std::clamp< float >( dT, 0.0f, 1.0f );
	if ( ( animState & AnimEnabled ) && ( animState & AnimPlay )
		&& scene->timeMin() != scene->timeMax() )
	{
		time += dT;

		if ( time > scene->timeMax() ) {
			if ( ( animState & AnimSwitch ) && !scene->animGroups.isEmpty() ) {
				int ix = scene->animGroups.indexOf( scene->animGroup );

				if ( ++ix >= scene->animGroups.count() )
					ix -= scene->animGroups.count();

				setSceneSequence( scene->animGroups.value( ix ) );
			} else if ( animState & AnimLoop ) {
				time = scene->timeMin();
			} else {
				// Animation has completed and is not looping
				//	or cycling through animations.
				// Reset time and state and then inform UI it has stopped.
				time = scene->timeMin();
				animState &= ~AnimPlay;
				emit sequenceStopped();
			}
		} else {
			// Animation is not done yet
		}

		emit sceneTimeChanged( time, scene->timeMin(), scene->timeMax() );
		update();
	}

	float	rotateStep = cfg.rotSpd * dT;
	// ACP: run the collision nudge ramp on the UNSCALED frame time, before
	// dT is rescaled for Starfield below.
	bool	nudging = nudgeTick( dT );
	// Fix movement speed for Starfield scale
	dT *= scale();
	float	moveStep = cfg.moveSpd * dT;

	// TODO: Some kind of input class for choosing the appropriate
	// keys based on user preferences of what app they would like to
	// emulate for the control scheme
	// Rotation
	if ( nudging ) {
		// ACP: the arrow keys are editing a collision block, not the camera.
	} else if ( kbd( Key_Shift ) && !frontalLight ) {
		if ( kbd( Key_RotateUp ) )    rotateLight( -rotateStep, 0.0f );
		if ( kbd( Key_RotateDown ) )  rotateLight( rotateStep, 0.0f );
		if ( kbd( Key_RotateLeft ) )  rotateLight( 0.0f, -rotateStep );
		if ( kbd( Key_RotateRight ) ) rotateLight( 0.0f, rotateStep );
	} else {
		if ( kbd( Key_RotateUp ) )    rotate( -rotateStep, 0, 0 );
		if ( kbd( Key_RotateDown ) )  rotate( rotateStep, 0, 0 );
		if ( kbd( Key_RotateLeft ) )  rotate( 0, 0, -rotateStep );
		if ( kbd( Key_RotateRight ) ) rotate( 0, 0, rotateStep );
	}

	// Movement
	if ( kbd( Key_MoveLeft ) ) move( moveStep, 0, 0 );
	if ( kbd( Key_MoveRight ) ) move( -moveStep, 0, 0 );
	if ( kbd( Key_MoveForward ) ) move( 0, 0, moveStep );
	if ( kbd( Key_MoveBack ) ) move( 0, 0, -moveStep );
	if ( kbd( Key_MoveDown ) ) move( 0, moveStep, 0 );
	if ( kbd( Key_MoveUp ) ) move( 0, -moveStep, 0 );

	// Focal Length
	if ( kbd( Key_ZoomIn ) )   setZoom( Zoom * std::sqrt( Settings::zoomOutScale ) );
	if ( kbd( Key_ZoomOut ) )  setZoom( Zoom * std::sqrt( Settings::zoomInScale ) );

	if ( mouseMov[0] != 0 || mouseMov[1] != 0 || mouseMov[2] != 0 ) {
		move( mouseMov[0], mouseMov[1], mouseMov[2] );
		mouseMov = Vector3();
	}

	if ( mouseRot[0] != 0 || mouseRot[1] != 0 || mouseRot[2] != 0 ) {
		rotate( mouseRot[0], mouseRot[1], mouseRot[2] );
		mouseRot = Vector3();
	}

	// update display without movement
	if ( kbd( Key_Update ) ) update();
}


// TODO: Separate widget
void GLView::saveImage()
{
	auto dlg = new QDialog( qApp->activeWindow() );
	QGridLayout * lay = new QGridLayout( dlg );
	dlg->setWindowTitle( tr( "Save View" ) );
	dlg->setLayout( lay );
	dlg->setMinimumWidth( 400 );

	// Save file format, quality and default screenshot path
	int imgFormat, jpegQuality, ss;
	QString imgPath;
	{
		QSettings settings;
		jpegQuality = settings.value( "JPEG/Quality", 90 ).toInt();
		imgFormat = settings.value( "Screenshot/Format", 0 ).toInt();
		imgFormat = std::clamp< int >( imgFormat, 0, 4 );
		imgPath = settings.value( "Screenshot/Folder", "screenshots" ).toString();
		ss = settings.value( "Screenshot/Size", 0 ).toInt();
		ss = std::clamp< int >( ss, 0, 3 );
	}

	QString date = QDateTime::currentDateTime().toString( "yyyyMMdd_HH-mm-ss" );
	QString name = model->getFilename();

	QString nifFolder = model->getFolder();
	static const char *	screenshotImgFormats[5] = {
		".jpg", ".png", ".webp", ".bmp", ".dds"
	};
	QString filename = name + (!name.isEmpty() ? "_" : "") + date + screenshotImgFormats[imgFormat];

	// Default: NifSkope directory
	QString nifskopePath = "screenshots/" + filename;
	// Absolute: NIF directory
	QString nifPath = nifFolder + (!nifFolder.isEmpty() ? "/" : "") + filename;

	FileSelector * file = new FileSelector( FileSelector::SaveFile, tr( "File" ), QBoxLayout::LeftToRight );
	file->setParent( dlg );
	file->setFilter( { "Images (*.jpg *.png *.webp *.bmp *.dds)", "JPEG (*.jpg)", "PNG (*.png)", "WebP (*.webp)", "BMP (*.bmp)", "DDS (*.dds)" } );
	file->setFile( imgPath + "/" + filename  );
	lay->addWidget( file, 0, 0, 1, -1 );

	QPushButton * nifskopeDir = new QPushButton( tr( "NifSkope Directory" ), dlg );
	nifskopeDir->setToolTip( tr( "Save to NifSkope screenshots directory" ) );

	QPushButton * niffileDir = new QPushButton( tr( "NIF Directory" ), dlg );
	niffileDir->setDisabled( nifFolder.isEmpty() );
	niffileDir->setToolTip( tr( "Save to NIF file directory" ) );

	lay->addWidget( nifskopeDir, 1, 0, 1, 1 );
	lay->addWidget( niffileDir, 1, 1, 1, 1 );

	QHBoxLayout * pixBox = new QHBoxLayout;
	pixBox->setAlignment( Qt::AlignRight );
	QSpinBox * pixQuality = new QSpinBox( dlg );
	pixQuality->setRange( -1, 100 );
	pixQuality->setSingleStep( 10 );
	pixQuality->setValue( jpegQuality );
	pixQuality->setSpecialValueText( tr( "Auto" ) );
	pixQuality->setMaximumWidth( pixQuality->minimumSizeHint().width() );
	pixBox->addWidget( new QLabel( tr( "JPEG Quality" ), dlg ) );
	pixBox->addWidget( pixQuality );
	lay->addLayout( pixBox, 1, 2, Qt::AlignRight );


	// Get max viewport size for platform
	GLint	dims[2];
	glGetIntegerv( GL_MAX_VIEWPORT_DIMS, dims );

	// Disable any of these that would exceed the max viewport size of the platform
	int	w = width();
	int	h = height();
	double	p = devicePixelRatioF();
	QRadioButton *	btnSS[4];
	for ( int i = 0; i < 4; i++ ) {
		QRadioButton* &	b = btnSS[i];
		b = new QRadioButton( ( i < 2 ? ( i == 0 ? "1x" : "2x" ) : ( i == 2 ? "4x" : "8x" ) ), dlg );
		b->setCheckable( true );
		if ( i > 0 ) {
			int	wp = int( p * ( w << i ) + 0.5 );
			int	hp = int( p * ( h << i ) + 0.5 );
			bool isDisabled = ( wp > dims[0] || hp > dims[1] );
			b->setDisabled( isDisabled );
			if ( isDisabled )
				ss = std::min< int >( ss, i - 1 );
		}
	}
	btnSS[ss]->setChecked( true );


	auto grpBox = new QGroupBox( tr( "Image Size" ), dlg );
	auto grpBoxLayout = new QHBoxLayout;
	grpBoxLayout->addWidget( btnSS[0] );
	grpBoxLayout->addWidget( btnSS[1] );
	grpBoxLayout->addWidget( btnSS[2] );
	grpBoxLayout->addWidget( btnSS[3] );
	grpBoxLayout->addWidget( new QLabel( "<b>Caution:</b><br/> 4x and 8x may be memory intensive.", dlg ) );
	grpBoxLayout->addStretch( 1 );
	grpBox->setLayout( grpBoxLayout );

	auto grpSize = new QButtonGroup( dlg );
	grpSize->addButton( btnSS[0], 0 );
	grpSize->addButton( btnSS[1], 1 );
	grpSize->addButton( btnSS[2], 2 );
	grpSize->addButton( btnSS[3], 3 );

	grpSize->setExclusive( true );

	lay->addWidget( grpBox, 2, 0, 1, -1 );


	QHBoxLayout * hBox = new QHBoxLayout;
	QPushButton * btnOk = new QPushButton( tr( "Save" ), dlg );
	QPushButton * btnCancel = new QPushButton( tr( "Cancel" ), dlg );
	hBox->addWidget( btnOk );
	hBox->addWidget( btnCancel );
	lay->addLayout( hBox, 3, 0, 1, -1 );

	// Set FileSelector to NifSkope dir (relative)
	connect( nifskopeDir, &QPushButton::clicked, [=]()
		{
			file->setText( nifskopePath );
			file->setFile( nifskopePath );
		}
	);
	// Set FileSelector to NIF File dir (absolute)
	connect( niffileDir, &QPushButton::clicked, [=]()
		{
			file->setText( nifPath );
			file->setFile( nifPath );
		}
	);

	// Validate on OK
	connect( btnOk, &QPushButton::clicked, [&]()
		{
			imgPath = file->file();
			for ( imgFormat = int( sizeof( screenshotImgFormats ) / sizeof( char * ) ); --imgFormat > 0; ) {
				if ( imgPath.endsWith( screenshotImgFormats[imgFormat], Qt::CaseInsensitive ) )
					break;
			}
#ifdef Q_OS_WIN32
			imgPath.replace( QChar('\\'), QChar('/') );
#endif
			imgPath.truncate( imgPath.lastIndexOf( QChar('/') ) );

			// Supersampling
			ss = grpSize->checkedId();

			// Save JPEG Quality and other settings
			QSettings settings;
			settings.setValue( "JPEG/Quality", pixQuality->value() );
			settings.setValue( "Screenshot/Format", imgFormat );
			if ( !imgPath.isEmpty() )
				settings.setValue( "Screenshot/Folder", imgPath );
			settings.setValue( "Screenshot/Size", ss );

			auto	prvContext = pushGLContext();

			// Resize viewport for supersampling
			if ( ss > 0 )
				resizeGL( int( p * ( w << ss ) + 0.5 ), int( p * ( h << ss ) + 0.5 ) );

			QSize	fboSize( getSizeInPixels() );
			auto	savedSceneOptions = scene->options;
			bool	haveAlpha = ( imgFormat == 1 || imgFormat == 4 );	// PNG or DDS
			std::string	err;

			QImage	rgbImg;
			const Color4 & c = cfg.background;
			try {
				QOpenGLFramebufferObjectFormat fboFmt;
				fboFmt.setTextureTarget( GL_TEXTURE_2D );
				fboFmt.setInternalTextureFormat( GL_SRGB8_ALPHA8 );
				fboFmt.setMipmap( false );
				fboFmt.setAttachment( QOpenGLFramebufferObject::Attachment::Depth );
				fboFmt.setSamples( 16 >> ss );

				QOpenGLFramebufferObject fbo( fboSize.width(), fboSize.height(), fboFmt );
				fbo.bind();

				if ( haveAlpha ) {
					glClearColor( c.red(), c.green(), c.blue(), 0.0f );
					scene->options = savedSceneOptions & ~( Scene::ShowAxes | Scene::ShowGrid );
				}
				paintGL();

				fbo.release();

				rgbImg = fbo.toImage();
			} catch ( std::exception & e ) {
				err = e.what();
			}

			// Restore settings and return viewport to original size
			scene->options = savedSceneOptions;
			glClearColor( c.red(), c.green(), c.blue(), c.alpha() );
			if ( ss > 0 )
				resizeGL( int( p * w + 0.5 ), int( p * h + 0.5 ) );

			popGLContext( prvContext );

			if ( !err.empty() ) {
				QMessageBox::critical( nullptr, "NifSkope error", QString::fromStdString( err ) );
				return;
			}

			rgbImg.reinterpretAsFormat( !haveAlpha ? QImage::Format_RGB32 : QImage::Format_ARGB32 );
			int	imgWidth = rgbImg.bytesPerLine() >> 2;
			int	imgHeight = rgbImg.height();

			try {
				if ( imgFormat != 4 ) {
					QImageWriter writer( file->file() );

					// Set Compression for formats that can use it
					writer.setCompression( 1 );

					// Handle JPEG/WebP Quality
					writer.setFormat( screenshotImgFormats[imgFormat] + 1 );
					int	q = pixQuality->value();
					if ( q < 0 )
						q = 75;
					switch ( imgFormat ) {
					case 0:	// JPEG
						writer.setQuality( 50 + q / 2 );
						writer.setOptimizedWrite( true );
						writer.setProgressiveScanWrite( true );
						break;
					case 1:	// PNG
						writer.setCompression( q );
						break;
					case 2:	// WebP
						writer.setQuality( 50 + q / 2 );
						break;
					}

					if ( !writer.write( rgbImg ) )
						throw NifSkopeError( "%s", writer.errorString().toStdString().c_str() );

				} else {	// DDS
					DDSOutputFile	writer( file->file().toStdString().c_str(), imgWidth, imgHeight,
											DDSInputFile::pixelFormatRGBA32 );
					// TODO: portable handling of byte order
					writer.writeData( rgbImg.constBits(), size_t( rgbImg.sizeInBytes() ) );
				}

				dlg->accept();

			} catch ( std::exception & e ) {
				QMessageBox::critical( nullptr, "NifSkope error", tr( "Could not save %1: %2" ).arg( file->file() ).arg( e.what() ) );
			}
		}
	);
	connect( btnCancel, &QPushButton::clicked, dlg, &QDialog::reject );

	if ( dlg->exec() != QDialog::Accepted ) {
		return;
	}
}


/*
 * QWidget Event Handlers
 */

void GLView::contextMenuEvent( QContextMenuEvent * e )
{
	if ( e->reason() == QContextMenuEvent::Keyboard || ( pressPos - lastPos ).manhattanLength() <= 10 ) {
		mouseButtonState = 0;
		contextMenuShiftModifier = bool( e->modifiers() & Qt::ShiftModifier );
		emit graphicsView->customContextMenuRequested( e->pos() );
		e->accept();
	}
}

void GLView::dragEnterEvent( QDragEnterEvent * e )
{
	// Intercept NIF files
	if ( e->mimeData()->hasUrls() ) {
		QList<QUrl> urls = e->mimeData()->urls();
		for ( auto url : urls ) {
			if ( url.scheme() == "file" ) {
				QString fn = url.toLocalFile();
				QFileInfo finfo( fn );
				if ( finfo.exists() && NifSkope::fileExtensions().contains( finfo.suffix(), Qt::CaseInsensitive ) ) {
					draggedNifs << finfo.absoluteFilePath();
				}
			}
		}

		if ( !draggedNifs.isEmpty() ) {
			e->accept();
			return;
		}
	}

	auto md = e->mimeData();
	if ( md && md->hasUrls() && md->urls().count() == 1 ) {
		QUrl url = md->urls().first();

		if ( url.scheme() == "file" ) {
			QString fn = url.toLocalFile();

			if ( textures->canLoad( fn ) ) {
				fnDragTex = textures->stripPath( fn, model->getFolder() );
				e->accept();
				return;
			}
		}
	}

	e->ignore();
}

void GLView::dragLeaveEvent( QDragLeaveEvent * e )
{
	if ( !draggedNifs.isEmpty() ) {
		draggedNifs.clear();
		e->ignore();
		return;
	}

	if ( iDragTarget.isValid() ) {
		model->set<QString>( iDragTarget, fnDragTexOrg );
		iDragTarget = QModelIndex();
		fnDragTex = fnDragTexOrg = QString();
	}
}

void GLView::dragMoveEvent( QDragMoveEvent * e )
{
	if ( !draggedNifs.isEmpty() ) {
		e->accept();
		return;
	}

	if ( iDragTarget.isValid() ) {
		model->set<QString>( iDragTarget, fnDragTexOrg );
		iDragTarget  = QModelIndex();
		fnDragTexOrg = QString();
	}

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
	QModelIndex iObj = model->getBlockIndex( indexAt( e->posF() ), "NiAVObject" );
#else
	QModelIndex iObj = model->getBlockIndex( indexAt( e->position() ), "NiAVObject" );
#endif

	if ( iObj.isValid() ) {
		for ( const auto l : model->getChildLinks( model->getBlockNumber( iObj ) ) ) {
			QModelIndex iTxt = model->getBlockIndex( l, "NiTexturingProperty" );

			if ( iTxt.isValid() ) {
				QModelIndex iSrc = model->getBlockIndex( model->getLink( iTxt, "Base Texture/Source" ), "NiSourceTexture" );

				if ( iSrc.isValid() ) {
					iDragTarget = model->getIndex( iSrc, "File Name" );

					if ( iDragTarget.isValid() ) {
						fnDragTexOrg = model->get<QString>( iDragTarget );
						model->set<QString>( iDragTarget, fnDragTex );
						e->accept();
						return;
					}
				}
			}
		}
	}

	e->ignore();
}

void GLView::dropEvent( QDropEvent * e )
{
	if ( !draggedNifs.isEmpty() ) {
		auto ns = qobject_cast<NifSkope *>( graphicsView->parent() );
		if ( ns )
			ns->openFiles( draggedNifs );

		draggedNifs.clear();
		e->accept();
		return;
	}

	iDragTarget = QModelIndex();
	fnDragTex = fnDragTexOrg = QString();
	e->accept();
}

void GLView::focusOutEvent( QFocusEvent * )
{
	kbdState = 0;
	mouseButtonState = 0;
}

int GLView::convertKeyCode( int n ) const
{
	switch ( n ) {
	case Qt::Key_Up:
		return Key_RotateUp;
	case Qt::Key_Down:
		return Key_RotateDown;
	case Qt::Key_Left:
		return Key_RotateLeft;
	case Qt::Key_Right:
		return Key_RotateRight;
	case Qt::Key_PageUp:
		return Key_ZoomIn;
	case Qt::Key_PageDown:
		return Key_ZoomOut;
	case Qt::Key_A:
		return Key_MoveLeft;
	case Qt::Key_D:
		return Key_MoveRight;
	case Qt::Key_W:
		return Key_MoveForward;
	case Qt::Key_S:
		return Key_MoveBack;
#if 0
	case Qt::Key_F:
		return Key_FrontView;
#endif
	case Qt::Key_Q:
		return Key_MoveDown;
	case Qt::Key_E:
		return Key_MoveUp;
	case Qt::Key_M:
		return Key_Update;
	case Qt::Key_Space:
		return Key_MoveCam;
	case Qt::Key_Shift:
		return Key_Shift;
	case Qt::Key_J:
		return Key_RotateXY;
	case Qt::Key_K:
		return Key_RotateZ;
	case Qt::Key_I:
		return Key_Scale;
	case Qt::Key_O:
		return Key_TranslateXY;
	// ACP collision nudge modifiers
	case Qt::Key_R:
		return Key_CapsuleRadius;
	case Qt::Key_X:
		return Key_AxisX;
	case Qt::Key_Y:
		return Key_AxisY;
	case Qt::Key_Z:
		return Key_AxisZ;
	}
	return -1;
}

void GLView::keyPressEvent( QKeyEvent * event )
{
	int	k = convertKeyCode( event->key() );
	// ACP: C / X / Y / Z are only nudge modifiers on their own.  With Ctrl or
	// Alt held they belong to the menu shortcuts (Ctrl+C, Ctrl+Z, ...), so
	// leave them alone.
	if ( ( k == Key_CapsuleRadius || k == Key_AxisX || k == Key_AxisY || k == Key_AxisZ )
	     && ( event->modifiers() & ( Qt::ControlModifier | Qt::AltModifier ) ) ) {
		event->ignore();
		return;
	}
	if ( k >= 0 ) {
		kbdState = kbdState | ( 1ULL << k );
		// ACP: an arrow TAP is exactly one step.  The per-frame ramp in
		// updateAnimationTime() only takes over once the key is held.
		if ( !event->isAutoRepeat()
		     && ( k == Key_RotateUp || k == Key_RotateDown
		          || k == Key_RotateLeft || k == Key_RotateRight )
		     && nudgeActive() ) {
			nudgeDir = ( k == Key_RotateUp || k == Key_RotateRight ? 1 : -1 );
			nudgeHeld = 0.0f;
			nudgeAccum = 0.0f;
			nudgeApply( nudgeDir );
		}
		if ( k != Key_Shift )
			return;
	} else {
		switch ( event->key() ) {
		case Qt::Key_Escape:
			doCompile = 1;

			if ( view == ViewWalk )
				doCenter = true;

			update();
			break;
		case Qt::Key_F:
		case Qt::Key_L:
		case Qt::Key_T:
			if ( event->modifiers() & Qt::ShiftModifier ) {
				if ( event->key() == Qt::Key_F ) {
					if ( !frontalLight ) {
						frontalLight = true;
						emit frontalLightChanged( true );
						update();
					}
				} else {
					float	d = ( event->key() == Qt::Key_T ? 0.0f : 90.0f );
					declination = d;
					planarAngle = d;
					if ( frontalLight ) {
						frontalLight = false;
						emit frontalLightChanged( false );
					}
					update();
				}
				return;
			}
			break;
		default:
			break;
		}
	}
	event->ignore();
}

void GLView::keyReleaseEvent( QKeyEvent * event )
{
	int	k = convertKeyCode( event->key() );
	// ACP: some platforms emit release/press pairs while a key auto-repeats.
	// Clearing the bit there would restart the nudge ramp on every repeat.
	if ( event->isAutoRepeat() && nudgeDir != 0 && k >= 0 ) {
		event->ignore();
		return;
	}
	if ( k >= 0 ) {
		kbdState = kbdState & ~( 1ULL << k );
		if ( k != Key_Shift )
			return;
	}
	event->ignore();
}

void GLView::mouseDoubleClickEvent( QMouseEvent * )
{
	/*
	doCompile = 1;
	if ( ! aViewWalk->isChecked() )
	doCenter = true;
	update();
	*/
}

void GLView::mouseMoveEvent( QMouseEvent * event )
{
	auto	newPos = getQMouseEventPosition( event );
	float	dx = newPos.x() - lastPos.x();
	float	dy = newPos.y() - lastPos.y();
	Qt::MouseButtons	buttonMask = Qt::MouseButtons( mouseButtonState );

	if ( ( buttonMask | event->buttons() ) != buttonMask ) [[unlikely]] {
		// work around button events being lost after activating the context menu
		buttonMask = buttonMask | event->buttons();
		mouseButtonState = std::uint32_t( buttonMask );
		dx = 0.0f;
		dy = 0.0f;
	}

	// ACP: a paint stroke, not a camera move.  Sampled from the last position
	// to this one so a fast drag does not leave gaps.
	//
	// event->buttons() is authoritative during a move, so a stroke whose
	// release never arrived -- which is what the workaround above exists for,
	// and a right-click to reach the Havok menu is exactly how it happens --
	// ends here, and takes the stale Left bit with it.  That bit matters well
	// beyond painting: the camera chain below is an if/else, and a Left bit
	// nobody is holding takes the first branch and starves everything after.
	if ( regionPainting ) {
		if ( !( event->buttons() & Qt::LeftButton ) ) {
			regionPainting = false;
			mouseButtonState = mouseButtonState & ~( std::uint32_t( Qt::LeftButton ) );
			buttonMask = buttonMask & ~Qt::MouseButtons( Qt::LeftButton );
		} else {
			regionBrush( lastPos, newPos, regionErasing );
			lastPos = newPos;
			return;
		}
	}

	// ACP: the brush is drawn as the cursor, so it has to follow the size, and
	// has to be given back when region select is switched off.
	if ( scene->isSelModeRegion() ) {
		if ( regionCursorRadius != scene->regionBrushRadius )
			updateRegionCursor();
	} else if ( regionCursorRadius >= 0 ) {
		unsetCursor();
		regionCursorRadius = -1;
	}

	// ACP: the middle button is tested FIRST, where it used to come after the
	// left.  Holding the wheel means pan and nothing else, so it should not be
	// reachable only when no other bit happens to be set -- a left bit left
	// behind by a lost release used to take panning away completely, with
	// nothing on screen to say why.
	if ( buttonMask & Qt::MiddleButton ) {
		float d = axis / (qMax( width(), height() ) + 1);
		mouseMov += Vector3( dx * d, -dy * d, 0.0f );
	} else if ( ( buttonMask & Qt::LeftButton ) && !kbd( Key_MoveCam ) ) {
		if ( kbd( Key_RotateXY ) || kbd( Key_RotateZ ) || kbd( Key_Scale ) || kbd( Key_TranslateXY ) )
			transformItem( dx, dy );
		else if ( !frontalLight && ( event->modifiers() & Qt::ShiftModifier )
		          && !scene->isSelModeRegion() )
			rotateLight( dy * 0.5f, dx * 0.5f );
		else
			mouseRot += Vector3( dy * 0.5f, 0.0f, dx * 0.5f );
	} else if ( ( buttonMask & Qt::LeftButton ) && kbd( Key_MoveCam ) ) {
		float d = axis / (qMax( width(), height() ) + 1);
		mouseMov += Vector3( dx * d, -dy * d, 0.0f );
	} else if ( buttonMask & Qt::RightButton ) {
		setDistance( Dist - (dx + dy) * (axis / (qMax( width(), height() ) + 1)) );
	}

	lastPos = newPos;
}

void GLView::mousePressEvent( QMouseEvent * event )
{
	mouseButtonState |= std::uint32_t( event->button() );
	if ( event->button() == Qt::ForwardButton || event->button() == Qt::BackButton ) {
		event->ignore();
		return;
	}

	lastPos = getQMouseEventPosition( event );

	pressPos = lastPos;

	// ACP: in region select the left button paints faces instead of orbiting,
	// and Ctrl erases them.  Shift is deliberately left to the camera, so the
	// model can still be turned around to paint the other side.
	if ( scene->isSelModeRegion() && event->button() == Qt::LeftButton ) {
		Qt::KeyboardModifiers	mods = event->modifiers();

		if ( mods & ( Qt::ShiftModifier | Qt::AltModifier ) ) {
			// Shift and Alt are the camera's in this mode, deliberately: the
			// model has to stay turnable to paint its other side.  Said out
			// loud, because a modifier the keyboard never reported released
			// -- one lost key-up is enough -- takes painting away with
			// nothing on screen to explain it, and the way out is to tap the
			// key, not to save the file and start again.
			setRegionHint( ( mods & Qt::ShiftModifier )
			               ? tr( "Shift held: camera. Tap Shift to paint." )
			               : tr( "Alt held: camera. Tap Alt to paint." ) );
		} else {
			RegionPick	hit = regionFaceAt( lastPos );
			int	targetBlock = scene->regionShapeBlock;

			// Press on empty space and the left button is the camera's,
			// exactly as it is with region select switched off -- the mode
			// should cost you the ability to turn the model around only while
			// you are actually over it.  A press on a DIFFERENT mesh than the
			// one the selection belongs to counts as empty space too: a hull
			// comes from one shape, so there is nothing for a stroke there to
			// do.  Esc first to move to another mesh.
			regionSeedValid = ( hit.onMesh && ( targetBlock < 0 || hit.blockNum == targetBlock ) );

			if ( regionSeedValid ) {
				regionSeedTri = hit.tri;
				regionPainting = true;
				// What a stroke does is decided by the face it starts on:
				// starting on painted ground erases, starting on bare ground
				// paints, so clicking a painted section is how you drop it.
				// Ctrl erases either way.
				regionStrokeBefore = scene->regionTris;
				regionSeedWasSelected = scene->regionTris.contains( regionSeedTri );
				regionErasing = ( regionSeedWasSelected || bool( mods & Qt::ControlModifier ) );
				regionBrush( lastPos, lastPos, regionErasing );
			} else if ( ( !hit.rendered || !hit.anyMesh ) && sceneHasGeometry() ) {
				// The brush does not read the picture on screen; it rasterises
				// the scene again, offscreen, into an image of block and
				// triangle numbers.  That render coming back with no mesh in
				// it while the scene is holding geometry to draw means the
				// scene is in a state it cannot be picked out of -- and the
				// cure is a rebuild, which is why saving the file appeared to
				// fix it.  Ask for the rebuild here instead, so the next press
				// works.
				//
				// Gated on there being geometry at all: a nif with no mesh in
				// it, only collision, would otherwise answer every press on
				// the background with this, and rebuild the scene each time.
				setRegionHint( tr( "view not ready: rebuilt, press again" ) );
				if ( !doCompile )
					doCompile = 1;
				update();
			} else if ( hit.onMesh ) {
				// On a mesh, but not the one the selection belongs to.
				setRegionHint( tr( "another mesh: Esc clears, then paint it" ) );
			}
		}
	}
}

void GLView::mouseReleaseEvent( QMouseEvent * event )
{
	mouseButtonState &= ~( std::uint32_t( event->button() ) );

	// ACP: a paint stroke is not a click, and must not change the current
	// block out from under the selection that was just painted.
	if ( regionPainting ) {
		regionPainting = false;
		if ( event->button() == Qt::LeftButton ) {
			// A click takes exactly what the brush covered and nothing more.
			// It used to flood-fill to the creases around the face, which
			// reads as the tool deciding for you: the faces beside the one
			// aimed at light up as well, and taking them back is work.  The
			// flood is on B, where it is asked for rather than assumed.
			regionStrokeBefore.clear();
			regionSeedValid = false;
			return;
		}
	}

	auto	evtPos = getQMouseEventPosition( event );
#ifdef Q_OS_LINUX
	bool	isColorPicker = bool( event->modifiers() & ( Qt::AltModifier | Qt::ControlModifier ) );
#else
	bool	isColorPicker = bool( event->modifiers() & Qt::AltModifier );
#endif
	if ( model && ( pressPos - evtPos ).manhattanLength() <= 3 ) {
		if ( event->button() == Qt::ForwardButton || event->button() == Qt::BackButton
			|| event->button() == Qt::MiddleButton ) {
			event->ignore();
			return;
		}

		if ( !isColorPicker ) {
			QModelIndex idx = indexAt( evtPos, bool( event->modifiers() & Qt::ShiftModifier ) );
			scene->currentBlock = model->getBlockIndex( idx );
			scene->currentIndex = idx.sibling( idx.row(), 0 );

			if ( idx.isValid() ) {
#if 0
				// this makes vertex selection slow, and may no longer be needed with newer Qt versions
				emit clicked( QModelIndex() ); // HACK: To get Block Details to update
#endif
				emit clicked( idx );
			}

		} else {
			// Color Picker / Eyedrop tool
			auto	prvContext = pushGLContext();
			{
				QOpenGLFramebufferObjectFormat fboFmt;
				fboFmt.setTextureTarget( GL_TEXTURE_2D );
				fboFmt.setInternalTextureFormat( GL_SRGB8 );
				fboFmt.setMipmap( false );
				fboFmt.setAttachment( QOpenGLFramebufferObject::Attachment::Depth );

				QOpenGLFramebufferObject fbo( pixelWidth, pixelHeight, fboFmt );
				fbo.bind();

				paintGL();

				fbo.release();

				QImage img( fbo.toImage() );

				QColor what = QColor( img.pixel( ( evtPos * devicePixelRatioF() ).toPoint() ) );

				glClearColor( what.redF(), what.greenF(), what.blueF(), what.alphaF() );
				// qDebug() << what;
			}
			popGLContext( prvContext );
		}

		update();
	}

	if ( event->button() == Qt::RightButton && !isColorPicker ) {
		QContextMenuEvent	e( QContextMenuEvent::Mouse,
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
								event->pos(), event->globalPos(),
#else
								evtPos.toPoint(), event->globalPosition().toPoint(),
#endif
								event->modifiers() );
		contextMenuEvent( &e );
	}
}

void GLView::wheelEvent( QWheelEvent * event )
{
	if ( view == ViewWalk ) {
		mouseMov += Vector3( 0, 0, double( event->angleDelta().y() ) / 4.0 ) * scale();
	} else {
		if (event->angleDelta().y() < 0)
			setDistance( Dist * Settings::zoomOutScale );
		else
			setDistance( Dist * Settings::zoomInScale );
	}
}

// ---------------------------------------------------------------------------
// ACP collision nudge
//
// Hold R, L, W, H, X, Y or Z and press an arrow key to edit the Havok collision
// block selected in the Block List.  One tap moves the RAW FIELD VALUE -- the
// number shown in Block Details, in Havok units, not world units -- by
// NUDGE_STEP.  Holding the arrow ramps the rate up so coarse moves are quick.
//
// Capsules and cylinders are treated alike throughout: both are an axis
// between two end points plus a radius.  See AxisEnds, below, for the two
// storage differences that implies.
//
//   R          capsule / cylinder       radius (every copy of it in the block)
//   L          capsule / cylinder       length, both ends about the midpoint
//   Shift+L    capsule / cylinder       length, first end only (second pinned)
//   Ctrl+L     capsule / cylinder       length, second end only (first pinned)
//   L/W/H      bhkBoxShape              Dimensions Y/X/Z (HALF-extents)
//   X/Y/Z      bhkConvexTransformShape  Transform translation on that axis
//   X/Y/Z      bhkCapsuleShape          both end points together
//   X/Y/Z      bhkRigidBodyT and co.    Translation on that axis
//   X/Y/Z      bhkConvexVerticesShape   every vertex together
//   Shift+X/Y/Z                         rotate about that axis instead
//   S          bhkConvexVerticesShape   scale about the hull's own centroid
//
// A CYLINDER is the exception: its Vertex A / Vertex B are Vector4, and each
// component is edited directly, so Shift and Ctrl pick a vertex rather than
// meaning "rotate".  A cylinder has no rotate key.
//
//   X/Y/Z/W          bhkCylinderShape   that component of BOTH vertices
//   Shift+X/Y/Z/W    bhkCylinderShape   Vertex A only
//   Alt+X/Y/Z/W      bhkCylinderShape   Vertex B only
//
// Up / Right increase, Down / Left decrease.  There is no undo, exactly as
// with the existing mouse-drag transform -- work on copies.
// ---------------------------------------------------------------------------

// ACP: the nudge keys are claimed application-wide, not just in the viewport.
// Selecting a collision block puts focus on the Block List, so without this the
// arrows would move the tree selection and C/X/Y/Z would trigger its
// type-ahead search -- which would change the selected block out from under
// the edit.
bool GLView::eventFilter( QObject * o, QEvent * e )
{
	QEvent::Type	t = e->type();

	// Never leave a modifier stuck down because the app lost focus mid-hold.
	if ( t == QEvent::ApplicationDeactivate || t == QEvent::WindowDeactivate ) {
		kbdState = kbdState & ~( ( 1ULL << Key_CapsuleRadius ) | ( 1ULL << Key_AxisX )
		                         | ( 1ULL << Key_AxisY ) | ( 1ULL << Key_AxisZ )
		                         | ( 1ULL << Key_AxisW ) | ( 1ULL << Key_DimW )
		                         | ( 1ULL << Key_DimL ) | ( 1ULL << Key_DimH ) );
		nudgeArrows = 0;
		nudgeCtrl = false;
		nudgeAlt = false;
		nudgeDir = 0;
		nudgeCtrl = false;
		// ACP: and never leave a paint stroke running because the app lost
		// focus mid-drag -- its mouse release will go somewhere else.
		regionPainting = false;
		return QOpenGLWindow::eventFilter( o, e );
	}

	if ( t != QEvent::KeyPress && t != QEvent::KeyRelease && t != QEvent::ShortcutOverride )
		return QOpenGLWindow::eventFilter( o, e );

	// Only this view's own window.
	QWidget *	fw = QApplication::focusWidget();
	if ( !( fw && graphicsView && fw->window() == graphicsView->window() ) )
		return QOpenGLWindow::eventFilter( o, e );

	// Never take keys away from somewhere text is being typed.
	if ( qobject_cast< QLineEdit * >( fw ) || qobject_cast< QAbstractSpinBox * >( fw )
	     || qobject_cast< QTextEdit * >( fw ) || qobject_cast< QPlainTextEdit * >( fw )
	     || qobject_cast< QComboBox * >( fw ) )
		return QOpenGLWindow::eventFilter( o, e );

	QKeyEvent *	ke = static_cast< QKeyEvent * >( e );

	if ( acpLogOn() ) {
		const char *	tn = ( t == QEvent::KeyPress ? "press"
		                       : ( t == QEvent::KeyRelease ? "release" : "override" ) );
		acpLog( QString( "filter %1 key=0x%2 mods=0x%3 rpt=%4 focus=%5" )
		        .arg( tn ).arg( ke->key(), 0, 16 )
		        .arg( unsigned( ke->modifiers() ), 0, 16 )
		        .arg( int( ke->isAutoRepeat() ) )
		        .arg( fw ? fw->metaObject()->className() : "none" ) );
	}

	// Track Ctrl before any early return, so releasing it is never missed and
	// cannot leave a stale "Ctrl held" behind while L is still down.  On the
	// release of Ctrl itself, modifiers() no longer reports it, hence the
	// explicit key test.
	if ( ke->key() == Qt::Key_Control )
		nudgeCtrl = ( t == QEvent::KeyPress );
	else if ( t != QEvent::ShortcutOverride )
		nudgeCtrl = bool( ke->modifiers() & Qt::ControlModifier );

	// Alt is tracked the same way, and for the same reason: nudgeTick() runs
	// on frames and has no event to ask.  Alt, not Ctrl, carries "Vertex B".
	if ( ke->key() == Qt::Key_Alt )
		nudgeAlt = ( t == QEvent::KeyPress );
	else if ( t != QEvent::ShortcutOverride )
		nudgeAlt = bool( ke->modifiers() & Qt::AltModifier );

	// ACP: region-select keys.  Every one is gated on the mode being on, so
	// none of them is taken away from anything while it is off.
	if ( scene->isSelModeRegion() && t == QEvent::KeyPress
	     && !( ke->modifiers() & ( Qt::ControlModifier | Qt::AltModifier ) ) ) {
		switch ( ke->key() ) {
		case Qt::Key_B:
			// B spreads the selection to the nearest crease; Shift+B takes the
			// whole connected piece, creases and all.
			regionGrow( bool( ke->modifiers() & Qt::ShiftModifier ) );
			return true;
		case Qt::Key_BracketLeft:
		case Qt::Key_BracketRight:
			{
				int	step = ( ke->key() == Qt::Key_BracketRight ? 2 : -2 );
				scene->regionBrushRadius = std::clamp( scene->regionBrushRadius + step, 1, 48 );
				updateRegionCursor();
			}
			return true;
		case Qt::Key_Comma:
		case Qt::Key_Period:
			{
				float	step = ( ke->key() == Qt::Key_Period ? 5.0f : -5.0f );
				scene->regionCreaseAngle = std::clamp( scene->regionCreaseAngle + step, 5.0f, 175.0f );
				if ( acpLogOn() )
					acpLog( QString( "region crease angle = %1" ).arg( double( scene->regionCreaseAngle ) ) );
			}
			return true;
		case Qt::Key_Escape:
			scene->clearRegionSelection();
			update();
			return true;
		default:
			break;
		}
	}

	bool	twoPoint = ( scene->nifModel && scene->currentBlock.isValid()
	                     && scene->nifModel->blockInherits( scene->currentBlock,
	                                                        { "bhkCapsuleShape",
	                                                          "bhkCylinderShape" } ) );
	bool	cylinder = ( scene->nifModel && scene->currentBlock.isValid()
	                     && scene->nifModel->blockInherits( scene->currentBlock,
	                                                        "bhkCylinderShape" ) );
	bool	hull = ( scene->nifModel && scene->currentBlock.isValid()
	                 && scene->nifModel->blockInherits( scene->currentBlock,
	                                                    "bhkConvexVerticesShape" ) );
	bool	isAxisKey = ( ke->key() == Qt::Key_X || ke->key() == Qt::Key_Y
	                      || ke->key() == Qt::Key_Z || ke->key() == Qt::Key_W );
	bool	isArrow = ( ke->key() == Qt::Key_Up || ke->key() == Qt::Key_Down
	                    || ke->key() == Qt::Key_Left || ke->key() == Qt::Key_Right );

	// Alt normally belongs to the menu bar, so it is passed straight through
	// -- except Alt+X / Y / Z / W while a cylinder is selected, which moves
	// Vertex B alone, and the arrows that follow it.  Alt was chosen over
	// Ctrl for exactly one reason: Ctrl+X, Ctrl+Y and Ctrl+Z are Cut, Redo
	// and Undo, and binding those shadowed all three.  Alt+X/Y/Z/W are not
	// NifSkope accelerators, and a bare Alt still reaches the menu bar.
	if ( ke->modifiers() & Qt::AltModifier ) {
		bool	isVert = ( cylinder && ( isAxisKey || ( isArrow && nudgeActive() ) ) );
		if ( !isVert )
			return QOpenGLWindow::eventFilter( o, e );
	}

	// Ctrl means a menu command, so it is passed straight through -- with one
	// exception: Ctrl+L, and the arrows that follow it, while a capsule or
	// cylinder is selected, which grows the second end.  Ctrl+L is unused in
	// NifSkope, whose own Ctrl bindings are Ctrl+F9, Ctrl+Alt+S, Ctrl+Up and
	// the standard Undo/Redo/Save/New/Cut/Copy/Paste -- none of which this
	// shadows.  The exception is NOT extended to a box, where Ctrl+L would
	// silently act like plain L.
	if ( ke->modifiers() & Qt::ControlModifier ) {
		bool	isL = ( ke->key() == Qt::Key_L );
		if ( !( twoPoint && ( isL || ( isArrow && nudgeActive() ) ) ) )
			return QOpenGLWindow::eventFilter( o, e );
	}

	int	k = convertKeyCode( ke->key() );
	// L / W / H are resolved here, not in convertKeyCode(), because both
	// already mean something else: bare L is the "Left View" menu shortcut and
	// W is camera-forward.  They are only taken over while a bhkBoxShape is
	// selected (L also while a capsule or cylinder is, for its length); the rest of
	// the time they do their usual job.
	//
	// W is the one key that means two different things to the nudge itself: a
	// box's width, or a cylinder vertex's fourth component.  The selected
	// block decides, here, so neither case has to test for the other later.
	switch ( ke->key() ) {
	case Qt::Key_W:
		k = ( cylinder ? Key_AxisW : Key_DimW );
		break;
	case Qt::Key_L:
		k = Key_DimL;
		break;
	case Qt::Key_H:
		k = Key_DimH;
		break;
	case Qt::Key_S:
		// S is camera-back, and stays camera-back unless a convex hull is
		// selected -- then it scales that hull.  Same trade W already makes
		// for a box width, and it costs the camera key only while a hull is
		// the current block.
		if ( hull )
			k = Key_HullScale;
		break;
	default:
		break;
	}

	// A bare menu shortcut is consulted BEFORE the key event is delivered -- a
	// QShortcutOverride accepted here cancels it for this press, so the key
	// arrives as an ordinary KeyPress instead.  This is what lets L serve both
	// purposes; the Z key was handled earlier by deleting its shortcut outright.
	if ( t == QEvent::ShortcutOverride ) {
		if ( ( k == Key_DimW || k == Key_DimL || k == Key_DimH || k == Key_AxisW )
		     && nudgeWouldClaim( k ) ) {
			e->accept();
			return true;
		}
		return QOpenGLWindow::eventFilter( o, e );
	}

	bool	press = ( t == QEvent::KeyPress );

	// R / X / Y / Z: tracked wherever focus is, and swallowed -- but only once
	// a block the nudge can actually edit is selected, so type-ahead search in
	// the Block List still works the rest of the time.
	if ( k == Key_CapsuleRadius || k == Key_AxisX || k == Key_AxisY || k == Key_AxisZ
	     || k == Key_AxisW || k == Key_DimW || k == Key_DimL || k == Key_DimH
	     || k == Key_HullScale ) {
		if ( press ) {
			if ( acpLogOn() )
				acpLog( QString( "  modkey k=%1 wouldClaim=%2" )
				        .arg( k ).arg( int( nudgeWouldClaim( k ) ) ) );
			if ( !nudgeWouldClaim( k ) )
				return QOpenGLWindow::eventFilter( o, e );
			kbdState = kbdState | ( 1ULL << k );
			if ( !nudgeActive() ) {
				kbdState = kbdState & ~( 1ULL << k );
				return QOpenGLWindow::eventFilter( o, e );
			}
		} else {
			bool	wasHeld = bool( ( kbdState >> k ) & 1 );
			kbdState = kbdState & ~( 1ULL << k );
			if ( !wasHeld )
				return QOpenGLWindow::eventFilter( o, e );
		}
		return true;
	}

	// Shift is tracked but passed on -- the Block List needs it for range
	// selection, and the viewport for the light.
	if ( k == Key_Shift ) {
		if ( press )
			kbdState = kbdState | ( 1ULL << k );
		else
			kbdState = kbdState & ~( 1ULL << k );
		return QOpenGLWindow::eventFilter( o, e );
	}

	// -------------------------------------------------------------------
	// Arrow keys.  A claimed arrow is recorded in nudgeArrows, NOT in
	// kbdState's Key_Rotate* bits.
	//
	// Those bits drive the CAMERA, and sharing them was a bug: let go of the
	// modifier before the arrow and nudgeActive() went false, so the release
	// hit the early return below and never cleared the bit.  With the Block
	// List focused, GLView::keyReleaseEvent never runs either, so nothing
	// else cleared it -- and updateAnimationTime(), no longer suppressed,
	// span the camera every frame until some unrelated key event happened to
	// clear the bit.  That is the "screen keeps rotating until I press
	// something" fault.
	//
	// A private mask cannot get stuck that way: the release clears it no
	// matter what the modifiers are doing, and the camera never sees a key
	// it was not given.
	// -------------------------------------------------------------------
	int	arrow = ( k == Key_RotateUp ? 0 : ( k == Key_RotateDown ? 1
	              : ( k == Key_RotateLeft ? 2 : ( k == Key_RotateRight ? 3 : -1 ) ) ) );
	if ( arrow < 0 )
		return QOpenGLWindow::eventFilter( o, e );
	unsigned int	bit = 1u << (unsigned int) arrow;

	if ( acpLogOn() )
		acpLog( QString( "  arrow=%1 press=%2 active=%3 claimedMask=%4" )
		        .arg( arrow ).arg( int( press ) ).arg( int( nudgeActive() ) )
		        .arg( nudgeArrows ) );

	if ( !press ) {
		// Only swallow a release whose press was ours; anything else is the
		// camera's and must pass through untouched.
		if ( !( nudgeArrows & bit ) )
			return QOpenGLWindow::eventFilter( o, e );
		if ( !ke->isAutoRepeat() ) {
			nudgeArrows = nudgeArrows & ~bit;
			if ( !nudgeArrows ) {
				nudgeDir = 0;
				nudgeHeld = 0.0f;
				nudgeAccum = 0.0f;
			}
		}
		return true;
	}

	if ( !nudgeActive() )
		return QOpenGLWindow::eventFilter( o, e );

	// The arrow belongs to the nudge now, whichever widget has focus.
	nudgeArrows = nudgeArrows | bit;
	if ( !ke->isAutoRepeat() ) {
		nudgeDir = ( arrow == 0 || arrow == 3 ? 1 : -1 );
		nudgeHeld = 0.0f;
		nudgeAccum = 0.0f;
		nudgeApply( nudgeDir );
	}
	return true;
}

// ---------------------------------------------------------------------------
// Capsules and cylinders are the same shape as far as the nudge is concerned:
// an axis between two end points, plus a radius.  Every key that works on one
// works on the other.  They differ only in two details, both handled here:
//
//   * field names -- "First Point"/"Second Point" against "Vertex A"/"Vertex B"
//   * storage -- a cylinder's end points are Vector4, a capsule's are Vector3.
//     Havok ignores the cylinder's W component, but it is READ BACK AND WRITTEN
//     AGAIN UNCHANGED rather than zeroed, so a nudge never touches a byte it
//     was not asked to.
//
// A cylinder also carries its radius in "Cylinder Radius" as well as the
// "Radius" it inherits from bhkSphereRepShape; both are written, as with the
// capsule's "Radius 1"/"Radius 2".
// ---------------------------------------------------------------------------

struct AxisEnds
{
	QModelIndex	i1, i2;
	bool		v4 = false;		//!< end points are Vector4 (cylinder)

	bool valid() const { return i1.isValid() && i2.isValid(); }
};

static AxisEnds axisEndsOf( const NifModel * nif, const QModelIndex & iBlock )
{
	AxisEnds	e;
	if ( !nif )
		return e;
	if ( nif->blockInherits( iBlock, "bhkCapsuleShape" ) ) {
		e.i1 = nif->getIndex( iBlock, "First Point" );
		e.i2 = nif->getIndex( iBlock, "Second Point" );
	} else if ( nif->blockInherits( iBlock, "bhkCylinderShape" ) ) {
		e.i1 = nif->getIndex( iBlock, "Vertex A" );
		e.i2 = nif->getIndex( iBlock, "Vertex B" );
		e.v4 = true;
	}
	return e;
}

static Vector3 axisEndGet( const NifModel * nif, const AxisEnds & e, bool second )
{
	const QModelIndex &	i = ( second ? e.i2 : e.i1 );
	if ( e.v4 )
		return Vector3( nif->get<Vector4>( i ) );
	return nif->get<Vector3>( i );
}

static void axisEndSet( NifModel * nif, const AxisEnds & e, bool second, const Vector3 & p )
{
	const QModelIndex &	i = ( second ? e.i2 : e.i1 );
	if ( e.v4 ) {
		Vector4	v = nif->get<Vector4>( i );
		nif->set<Vector4>( i, Vector4( p[0], p[1], p[2], v[3] ) );	// W kept
		return;
	}
	nif->set<Vector3>( i, p );
}

bool GLView::nudgeWouldClaim( int k ) const
{
	if ( !( scene->nifModel && scene->currentBlock.isValid() ) )
		return false;
	const NifModel *	nif = scene->nifModel;
	const QModelIndex &	iBlock = scene->currentBlock;
	switch ( k ) {
	case Key_CapsuleRadius:
		return nif->blockInherits( iBlock, { "bhkCapsuleShape", "bhkCylinderShape" } );
	case Key_DimL:
		// L is length: a box half-extent, or the end-to-end distance of a
		// capsule or cylinder.
		return nif->blockInherits( iBlock, { "bhkBoxShape", "bhkCapsuleShape", "bhkCylinderShape" } );
	case Key_DimW:
	case Key_DimH:
		return nif->blockInherits( iBlock, "bhkBoxShape" );
	case Key_AxisW:
		// The fourth component exists only on a cylinder's Vertex A / Vertex B.
		return nif->blockInherits( iBlock, "bhkCylinderShape" );
	case Key_HullScale:
		return nif->blockInherits( iBlock, "bhkConvexVerticesShape" );
	case Key_AxisX:
	case Key_AxisY:
	case Key_AxisZ:
		if ( nif->blockInherits( iBlock, { "bhkConvexTransformShape", "bhkTransformShape",
		                                   "bhkCapsuleShape", "bhkCylinderShape",
		                                   "bhkConvexVerticesShape" } ) )
			return true;
		// Shift + axis rotates: a rigid body carries a Rotation, not a Translation.
		return nif->getIndex( iBlock, ( kbd( Key_Shift ) ? "Rotation" : "Translation" ) ).isValid();
	}
	return false;
}

bool GLView::nudgeActive() const
{
	static const int	modifiers[9] = {
		Key_CapsuleRadius, Key_AxisX, Key_AxisY, Key_AxisZ, Key_AxisW,
		Key_DimW, Key_DimL, Key_DimH, Key_HullScale
	};
	for ( int i = 0; i < 9; i++ ) {
		if ( kbd( modifiers[i] ) && nudgeWouldClaim( modifiers[i] ) )
			return true;
	}
	return false;
}

//! The support distance of a half space: the largest dot product of `n` with
//! any hull vertex.  A bhkConvexVerticesShape's stored `w` is this distance
//! negated, give or take whatever offset that particular file carries.
static float hullSupport( const Vector3 & n, const QVector<Vector4> & verts )
{
	float	best = -3.0e38f;
	for ( const Vector4 & v : verts ) {
		float	t = Vector3::dotproduct( n, Vector3( v ) );
		if ( t > best )
			best = t;
	}
	return ( best > -3.0e38f ? best : 0.0f );
}


bool GLView::nudgeApply( int steps )
{
	if ( steps == 0 )
		return false;
	if ( !( scene->nifModel && scene->currentBlock.isValid() ) )
		return false;
	NifModel *	nif = const_cast< NifModel * >( scene->nifModel );
	QModelIndex	iBlock = scene->currentBlock;
	float	d = float( steps ) * NUDGE_STEP;

	if ( acpLogOn() )
		acpLog( QString( "  apply steps=%1 block=%2" )
		        .arg( steps ).arg( nif->itemName( iBlock ) ) );

	// R: capsule or cylinder radius.  Both store it more than once -- a capsule
	// as Radius/Radius 1/Radius 2, a cylinder as Radius/Cylinder Radius -- and
	// every copy must agree, or the shape renders and collides inconsistently.
	// Fields the block does not have are skipped, so one list serves both.
	if ( kbd( Key_CapsuleRadius )
	     && nif->blockInherits( iBlock, { "bhkCapsuleShape", "bhkCylinderShape" } ) ) {
		QModelIndex	iR = nif->getIndex( iBlock, "Radius" );
		if ( !iR.isValid() )
			return false;
		float	r = nif->get<float>( iR ) + d;
		if ( r < NUDGE_STEP )
			r = NUDGE_STEP;		// never let a radius reach zero or go negative
		static const char * const	radiusFields[4] = {
			"Radius", "Radius 1", "Radius 2", "Cylinder Radius"
		};
		for ( int j = 0; j < 4; j++ ) {
			if ( QModelIndex i = nif->getIndex( iBlock, radiusFields[j] ); i.isValid() )
				nif->set<float>( i, r );
		}
		return true;
	}

	// L on a capsule or cylinder: LENGTH.  Neither stores a length -- it is the
	// distance between the two end points -- so the points slide along the
	// shape's OWN axis, never a world axis, which is what keeps a tilted shape
	// tilted.
	//
	//   L           both ends, symmetrically about the midpoint: NUDGE_STEP at
	//               each end, twice that overall, exactly as the box behaves
	//   Shift + L   the First Point end only
	//   Ctrl  + L   the Second Point end only
	if ( kbd( Key_DimL )
	     && nif->blockInherits( iBlock, { "bhkCapsuleShape", "bhkCylinderShape" } ) ) {
		AxisEnds	e = axisEndsOf( nif, iBlock );
		if ( !e.valid() )
			return false;
		Vector3	p1 = axisEndGet( nif, e, false );
		Vector3	p2 = axisEndGet( nif, e, true );
		Vector3	ax = p2 - p1;
		float	len = ax.length();
		if ( len < 1.0e-6f )
			return false;		// degenerate: no axis to grow along
		ax = ax / len;

		// Shift+L moves ONLY the First Point end, Ctrl+L ONLY the Second Point
		// end; plain L moves both.  Holding both is ambiguous, so it does
		// nothing rather than pick one.  With one end pinned the length changes
		// by d, not 2d, and the capsule's midpoint shifts by d/2 -- unavoidable,
		// and the reason plain L exists alongside these.
		//
		// The moved end is written from the PINNED end plus the new length, not
		// by adding d to its own position, so the pinned end stays bit-exact
		// and the length is exact no matter how many taps it took to get there.
		bool	only1 = kbd( Key_Shift );
		bool	only2 = nudgeCtrl;
		if ( only1 && only2 )
			return false;
		if ( only1 || only2 ) {
			float	n = len + d;
			if ( n < NUDGE_STEP )
				n = NUDGE_STEP;		// never let the ends cross over
			if ( only1 )
				axisEndSet( nif, e, false, p2 - ax * n );
			else
				axisEndSet( nif, e, true, p1 + ax * n );
			return true;
		}

		float	h = len * 0.5f + d;
		if ( h < NUDGE_STEP )
			h = NUDGE_STEP;		// never let the two end points cross over
		Vector3	mid = ( p1 + p2 ) / 2.0f;
		axisEndSet( nif, e, false, mid - ax * h );
		axisEndSet( nif, e, true, mid + ax * h );
		return true;
	}

	// L / W / H: bhkBoxShape `Dimensions`.  These are HALF-extents, so one tap
	// grows the box by NUDGE_STEP on each side -- twice that overall -- and it
	// grows symmetrically about its own centre, since a box has no position of
	// its own (its placement lives in the parent bhkConvexTransformShape).
	if ( kbd( Key_DimW ) || kbd( Key_DimL ) || kbd( Key_DimH ) ) {
		if ( !nif->blockInherits( iBlock, "bhkBoxShape" ) )
			return false;
		QModelIndex	i = nif->getIndex( iBlock, "Dimensions" );
		if ( !i.isValid() )
			return false;
		unsigned int	c = ( kbd( Key_DimW ) ? 0u : ( kbd( Key_DimL ) ? 1u : 2u ) );
		Vector3	v = nif->get<Vector3>( i );
		float	n = v[c] + d;
		if ( n < NUDGE_STEP )
			n = NUDGE_STEP;		// a half-extent must never reach zero
		v[c] = n;
		nif->set<Vector3>( i, v );
		return true;
	}

	// -------------------------------------------------------------------
	// A CONVEX HULL, moved as a unit.
	//
	// bhkConvexVerticesShape has no transform of its own -- it is a bag of
	// vertices beside a bag of half spaces -- so until now converting a
	// cylinder to a hull was the LAST edit that shape could ever receive.
	// The nudge had nothing to grab, and a hull one unit out of place had to
	// be rebuilt from scratch.
	//
	//   X / Y / Z           translate the whole hull
	//   Shift + X / Y / Z   rotate it about its own centroid
	//   S                   scale it about its own centroid
	//
	// Every plane keeps its OWN offset from the vertex it supports, rather
	// than being recomputed to a fixed convention.  A hull may fold in a
	// radius term, carry a deliberate outward grow, or -- on a file from
	// before the 2026-11-29 sign fix -- store the inverted sign, and moving
	// a shape is not the moment to silently change any of those.  Translate
	// and rotate are rigid, so preserving the offset is exact; scale keeps it
	// a fixed distance while the geometry around it grows.
	//
	// The arrays are left in the order they were found.  Vanilla files keep
	// both sorted lexicographically, but neither is indexed by anything else,
	// and re-sorting on every tap would make the rows jump about in Block
	// Details while you are watching the number you are editing.
	// -------------------------------------------------------------------
	if ( nif->blockInherits( iBlock, "bhkConvexVerticesShape" ) ) {
		QVector<Vector4>	verts = nif->getArray<Vector4>( iBlock, "Vertices" );
		QVector<Vector4>	norms = nif->getArray<Vector4>( iBlock, "Normals" );
		if ( verts.size() < 4 )
			return false;

		// Measured before anything moves, written back after.
		QVector<float>	delta( norms.size(), 0.0f );
		for ( int i = 0; i < norms.size(); i++ )
			delta[i] = norms[i][3] + hullSupport( Vector3( norms[i] ), verts );

		Vector3	c( 0.0f, 0.0f, 0.0f );
		for ( const Vector4 & v : verts )
			c = c + Vector3( v );
		c = c / float( verts.size() );

		if ( kbd( Key_HullScale ) ) {
			// Sized so the vertex furthest from the centroid moves one
			// NUDGE_STEP per tap, which keeps the key's feel the same as
			// every other nudge rather than making it depend on the hull.
			float	r = 0.0f;
			for ( const Vector4 & v : verts ) {
				float	t = ( Vector3( v ) - c ).length();
				if ( t > r )
					r = t;
			}
			if ( r < 1.0e-6f )
				return false;		// degenerate: nothing to scale about
			float	rn = r + d;
			if ( rn < NUDGE_STEP )
				rn = NUDGE_STEP;	// never let a hull collapse or turn inside out
			float	sc = rn / r;
			for ( int i = 0; i < verts.size(); i++ ) {
				Vector3	q = c + ( ( Vector3( verts[i] ) - c ) * sc );
				verts[i] = Vector4( q[0], q[1], q[2], verts[i][3] );
			}
		} else {
			int	hAxis = ( kbd( Key_AxisX ) ? 0 : ( kbd( Key_AxisY ) ? 1
			              : ( kbd( Key_AxisZ ) ? 2 : -1 ) ) );
			if ( hAxis < 0 )
				return false;

			if ( kbd( Key_Shift ) ) {
				float	ang = float( steps ) * NUDGE_ROT_STEP
				              * float( 3.14159265358979324 / 180.0 );
				Matrix	rd;
				rd.fromEuler( ( hAxis == 0 ? ang : 0.0f ), ( hAxis == 1 ? ang : 0.0f ),
				              ( hAxis == 2 ? ang : 0.0f ) );
				for ( int i = 0; i < verts.size(); i++ ) {
					Vector3	q = c + ( rd * ( Vector3( verts[i] ) - c ) );
					verts[i] = Vector4( q[0], q[1], q[2], verts[i][3] );
				}
				// A rotation is orthonormal, so the normals stay unit length
				// and only need turning, never renormalising.
				for ( int i = 0; i < norms.size(); i++ ) {
					Vector3	n = rd * Vector3( norms[i] );
					norms[i] = Vector4( n[0], n[1], n[2], norms[i][3] );
				}
			} else {
				for ( int i = 0; i < verts.size(); i++ ) {
					unsigned int	cc = (unsigned int) hAxis;
					verts[i][cc] = verts[i][cc] + d;
				}
			}
		}

		for ( int i = 0; i < norms.size(); i++ )
			norms[i][3] = delta[i] - hullSupport( Vector3( norms[i] ), verts );

		nif->setArray<Vector4>( iBlock, "Vertices", verts );
		nif->setArray<Vector4>( iBlock, "Normals", norms );
		return true;
	}

	int	axis = ( kbd( Key_AxisX ) ? 0 : ( kbd( Key_AxisY ) ? 1
	             : ( kbd( Key_AxisZ ) ? 2 : ( kbd( Key_AxisW ) ? 3 : -1 ) ) ) );
	if ( axis < 0 )
		return false;

	// -------------------------------------------------------------------
	// A CYLINDER is edited per vertex, not as a whole.  Its Vertex A and
	// Vertex B are Vector4, and all four components are addressable:
	//
	//   X / Y / Z / W           both vertices move together
	//   Shift + X / Y / Z / W   Vertex A only
	//   Alt   + X / Y / Z / W   Vertex B only
	//
	// This branch sits BEFORE the Shift-rotate branch below, and returns, so
	// a cylinder never reaches it: Shift on a cylinder means "Vertex A", not
	// "rotate".  Capsules and transform shapes still rotate with Shift.
	// Holding Shift and Ctrl together is ambiguous and does nothing.
	//
	// W is written like any other component.  Havok ignores it, but it is a
	// real field the user can see in Block Details, and nothing else in the
	// editor offers a way to step it.
	// -------------------------------------------------------------------
	if ( nif->blockInherits( iBlock, "bhkCylinderShape" ) ) {
		QModelIndex	iA = nif->getIndex( iBlock, "Vertex A" );
		QModelIndex	iB = nif->getIndex( iBlock, "Vertex B" );
		if ( !( iA.isValid() && iB.isValid() ) )
			return false;
		bool	onlyA = kbd( Key_Shift );
		bool	onlyB = nudgeAlt;
		if ( acpLogOn() )
			acpLog( QString( "  cyl axis=%1 d=%2 onlyA=%3 onlyB=%4" )
			        .arg( axis ).arg( double( d ), 0, 'g', 9 )
			        .arg( int( onlyA ) ).arg( int( onlyB ) ) );
		if ( onlyA && onlyB )
			return false;
		for ( int j = 0; j < 2; j++ ) {
			if ( ( j == 0 && onlyB ) || ( j == 1 && onlyA ) )
				continue;
			const QModelIndex &	i = ( j == 0 ? iA : iB );
			Vector4	v = nif->get<Vector4>( i );
			float	before = v[(unsigned int) axis];
			v[(unsigned int) axis] = before + d;
			nif->set<Vector4>( i, v );
			if ( acpLogOn() ) {
				float	after = nif->get<Vector4>( i )[(unsigned int) axis];
				acpLog( QString( "    vert%1 %2 -> wrote %3 -> reads %4" )
				        .arg( j == 0 ? "A" : "B" )
				        .arg( double( before ), 0, 'g', 9 )
				        .arg( double( before + d ), 0, 'g', 9 )
				        .arg( double( after ), 0, 'g', 9 ) );
			}
		}
		return true;
	}

	// -------------------------------------------------------------------
	// Shift + X/Y/Z: ROTATE about that axis, through the shape's own origin.
	//
	// The delta is built with fromEuler(), which for a single non-zero angle
	// is exactly a rotation about that one axis -- no Euler ambiguity.  It is
	// then MULTIPLIED into the stored rotation.  Decomposing the stored
	// rotation to Euler, changing one angle and recomposing would drift and
	// would break at gimbal lock; this cannot.
	//
	// Note `Matrix` is row-major m[row][col] while `Matrix4` is column-major
	// m[col][row].  Mixing them up silently transposes the rotation.
	// -------------------------------------------------------------------
	if ( kbd( Key_Shift ) ) {
		float	ang = float( steps ) * NUDGE_ROT_STEP * float( 3.14159265358979324 / 180.0 );
		Matrix	rd;
		rd.fromEuler( ( axis == 0 ? ang : 0.0f ), ( axis == 1 ? ang : 0.0f ), ( axis == 2 ? ang : 0.0f ) );

		if ( nif->blockInherits( iBlock, { "bhkConvexTransformShape", "bhkTransformShape" } ) ) {
			QModelIndex	i = nif->getIndex( iBlock, "Transform" );
			if ( !i.isValid() )
				return false;
			Matrix4	m = nif->get<Matrix4>( i );
			// Rotate the three basis columns, leave column 3 (the translation)
			// alone, so the shape spins in place instead of orbiting.
			for ( unsigned int c = 0; c < 3; c++ ) {
				float	v0 = m( c, 0 ), v1 = m( c, 1 ), v2 = m( c, 2 );
				for ( unsigned int r = 0; r < 3; r++ )
					m( c, r ) = rd( r, 0 ) * v0 + rd( r, 1 ) * v1 + rd( r, 2 ) * v2;
			}
			nif->set<Matrix4>( i, m );
			return true;
		}

		// A capsule has no rotation of its own -- swing both end points about
		// their midpoint, which is the same thing.  A cylinder never gets here:
		// it returned above, where Shift means "Vertex A only" instead.
		if ( nif->blockInherits( iBlock, "bhkCapsuleShape" ) ) {
			AxisEnds	e = axisEndsOf( nif, iBlock );
			if ( !e.valid() )
				return false;
			Vector3	p1 = axisEndGet( nif, e, false );
			Vector3	p2 = axisEndGet( nif, e, true );
			Vector3	mid = ( p1 + p2 ) / 2.0f;
			axisEndSet( nif, e, false, mid + ( rd * ( p1 - mid ) ) );
			axisEndSet( nif, e, true, mid + ( rd * ( p2 - mid ) ) );
			return true;
		}

		// bhkRigidBodyT stores an hkQuaternion.
		if ( QModelIndex i = nif->getIndex( iBlock, "Rotation" ); i.isValid() ) {
			Matrix	m;
			m.fromQuat( nif->get<Quat>( i ) );
			m = rd * m;
			nif->set<Quat>( i, m.toQuat() );
			return true;
		}
		return false;
	}

	// A Matrix44 is stored OpenGL column-major, so the translation is the
	// fourth column: m[3][0..2].
	if ( nif->blockInherits( iBlock, { "bhkConvexTransformShape", "bhkTransformShape" } ) ) {
		if ( QModelIndex i = nif->getIndex( iBlock, "Transform" ); i.isValid() ) {
			Matrix4	m = nif->get<Matrix4>( i );
			m( 3, (unsigned int) axis ) = m( 3, (unsigned int) axis ) + d;
			nif->set<Matrix4>( i, m );
			return true;
		}
		return false;
	}

	// A capsule has no transform of its own; both end points move together.
	// A cylinder never gets here -- it is handled per vertex, above.
	if ( nif->blockInherits( iBlock, "bhkCapsuleShape" ) ) {
		AxisEnds	e = axisEndsOf( nif, iBlock );
		if ( !e.valid() )
			return false;
		for ( int j = 0; j < 2; j++ ) {
			Vector3	v = axisEndGet( nif, e, bool( j ) );
			v[(unsigned int) axis] = v[(unsigned int) axis] + d;
			axisEndSet( nif, e, bool( j ), v );
		}
		return true;
	}

	// bhkRigidBodyT and anything else carrying a plain Translation.
	if ( QModelIndex i = nif->getIndex( iBlock, "Translation" ); i.isValid() ) {
		Vector3	v = nif->get<Vector3>( i );
		v[(unsigned int) axis] = v[(unsigned int) axis] + d;
		nif->set<Vector3>( i, v );
		return true;
	}
	return false;
}

bool GLView::nudgeTick( float dT )
{
	// Read the nudge's own arrow mask, not the camera's rotate bits.
	int	dir = 0;
	if ( nudgeArrows & ( ( 1u << 0 ) | ( 1u << 3 ) ) )	// Up, Right
		dir += 1;
	if ( nudgeArrows & ( ( 1u << 1 ) | ( 1u << 2 ) ) )	// Down, Left
		dir -= 1;

	if ( dir == 0 || !nudgeActive() ) {
		nudgeDir = 0;
		nudgeHeld = 0.0f;
		nudgeAccum = 0.0f;
		return false;
	}

	if ( dir != nudgeDir ) {
		// Direction changed without the key going up -- restart the ramp.
		nudgeDir = dir;
		nudgeHeld = 0.0f;
		nudgeAccum = 0.0f;
		return true;
	}

	nudgeHeld += dT;
	// The tap itself was applied in keyPressEvent.  Hold past the delay and
	// the rate starts at 30 steps/s and doubles every 0.6 s, capped at 1500.
	static const float	holdDelay = 0.35f;
	if ( nudgeHeld <= holdDelay )
		return true;

	float	rate = 30.0f * std::exp2( ( nudgeHeld - holdDelay ) / 0.6f );
	if ( rate > 1500.0f )
		rate = 1500.0f;

	nudgeAccum += rate * dT;
	int	n = int( nudgeAccum );
	if ( n > 0 ) {
		nudgeAccum -= float( n );
		nudgeApply( n * dir );
	}
	return true;
}

void GLView::transformItem( float dx, float dy )
{
	if ( !( std::max( std::fabs( dx ), std::fabs( dy ) ) > 0.01f ) )
		return;
	if ( !( scene->nifModel && scene->renderer && scene->currentBlock.isValid() ) )
		return;
	NifModel *	nif = const_cast< NifModel * >( scene->nifModel );
	QModelIndex	iBlock = scene->currentBlock;
	if ( !nif->blockInherits( iBlock, { "BSGeometry", "BSTriShape", "NiNode", "NiTriBasedGeom" } ) )
		return;
	Node *	node = scene->getNode( nif, iBlock );
	if ( !node )
		return;
	Shape *	shape = dynamic_cast< Shape * >( node );
	if ( shape && shape->iSkin.isValid() )
		return;
	dx = dx * 2.0f / float( width() );
	dy = dy * -2.0f / float( height() );
	if ( kbd( Key_TranslateXY ) ) {
		glProjection( 0, 0 );
		Matrix4	m( &( scene->renderer->globalUniforms->projectionMatrix[0][0] ) );
		m = m * scene->view;
		if ( auto p = node->parentNode(); p )
			m = m * p->worldTrans();
		FloatVector4	v0( 0.0f );
		if ( shape && !shape->verts.isEmpty() ) {
			const Vector3 *	vp = shape->verts.constData();
			int	n = int( shape->verts.size() );
			for ( int i = 0; i < n; i++, vp++ )
				v0 += FloatVector4::convertVector3( vp->data() );
			v0 = v0 / float( n );
		}
		v0[3] = 1.0f;
		v0 = node->localTrans().toMatrix4() * v0;
		FloatVector4	v( v0 );
		v = m * v;
		float	w = v[3];
		if ( w > 0.000001f ) {
			v = v / w;
			if ( v[2] >= -1.0f && v[2] <= 1.0f ) {
				v += FloatVector4( dx, dy, 0.0f, 0.0f );
				v = m.inverted() * ( v * w );
				if ( auto i = nif->getIndex( iBlock, "Translation" ); i.isValid() )
					nif->set<Vector3>( i, nif->get<Vector3>( i ) + Vector3( v - v0 ) );
			}
		}
	}
	if ( kbd( Key_Scale ) ) {
		if ( auto i = nif->getIndex( iBlock, "Scale" ); i.isValid() )
			nif->set<float>( i, nif->get<float>( i ) * float( std::exp2( dx + dy ) ) );
	}
	if ( kbd( Key_RotateXY ) || kbd( Key_RotateZ ) ) {
		if ( auto i = nif->getIndex( iBlock, "Rotation" ); i.isValid() ) {
			Matrix	m0 = scene->view.rotation;
			if ( auto p = node->parentNode(); p )
				m0 = m0 * p->worldTrans().rotation;
			Matrix	m = m0 * nif->get<Matrix>( i );
			Matrix	r;
			float	x = ( kbd( Key_RotateXY ) ? dy * -3.14159265f : 0.0f );
			float	y = ( kbd( Key_RotateXY ) ? dx * 3.14159265f : 0.0f );
			float	z = ( kbd( Key_RotateZ ) ? ( dx + dy ) * -3.14159265f : 0.0f );
			r.fromEuler( x, y, z );
			m = r * m;
			m = m0.inverted() * m;
			m.toEuler( x, y, z );
			m.fromEuler( x, y, z );
			nif->set<Matrix>( i, m );
		}
	}
}

const char * GLView::getGLErrorString( int err )
{
	switch ( err ) {
	case GL_NO_ERROR:
		return "No Error";
	case GL_INVALID_ENUM:
		return "GL_INVALID_ENUM";
	case GL_INVALID_VALUE:
		return "GL_INVALID_VALUE";
	case GL_INVALID_OPERATION:
		return "GL_INVALID_OPERATION";
	case GL_INVALID_FRAMEBUFFER_OPERATION:
		return "GL_INVALID_FRAMEBUFFER_OPERATION";
	case GL_OUT_OF_MEMORY:
		return "GL_OUT_OF_MEMORY";
	case GL_STACK_UNDERFLOW:
		return "GL_STACK_UNDERFLOW";
	case GL_STACK_OVERFLOW:
		return "GL_STACK_OVERFLOW";
	}
	return "Unknown OpenGL Error";
}
