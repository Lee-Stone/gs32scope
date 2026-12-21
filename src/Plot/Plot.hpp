#ifndef _PLOT_HPP
#define _PLOT_HPP

#include <array>
#include <atomic>
#include <optional>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ScrollingBuffer.hpp"
#include "Variable.hpp"

class Plot
{
   public:
	enum class displayFormat
	{
		DEC = 0,
		HEX = 1,
		BIN = 2,
	};
	struct Series
	{
		Variable* var = nullptr;
		displayFormat format = displayFormat::DEC;
		std::unique_ptr<ScrollingBuffer<double>> buffer;
		std::atomic<std::shared_ptr<const std::vector<double>>> arrayValues;
		bool visible = true;

		void addPointFromVar() { buffer->addPoint(var->getValue()); }
	};

	enum class Type : uint8_t
	{
		CURVE = 0,
		BAR = 1,
		TABLE = 2,
		XY = 3
	};
	static constexpr std::array types{Type::CURVE, Type::TABLE, Type::XY, Type::BAR};
	static const char* typeLabel(Type type);

	enum class Domain : uint8_t
	{
		ANALOG = 0,
		DIGITAL = 1,
	};

	enum class CursorMode : uint8_t
	{
		X_ONLY = 0,
		Y_ONLY = 1,
		X_AND_Y = 2
	};

	enum class HighlightCondition : uint8_t
	{
		ABOVE = 0,
		BELOW = 1,
		EQUAL = 2,
		NOT_EQUAL = 3,
		ABOVE_OR_EQUAL = 4,
		BELOW_OR_EQUAL = 5
	};

	enum class TraceVarType : uint8_t
	{
		U8 = 0,
		I8 = 1,
		U16 = 2,
		I16 = 3,
		U32 = 4,
		I32 = 5,
		F32 = 6
	};

	class DragRect
	{
	   public:
		bool getState() const { return state; }
		void setState(bool newState) { state = newState; }

		double getValueX0() const { return std::min(rect.x0, rect.x1); }
		double getValueX1() const { return std::max(rect.x0, rect.x1); }

		void setValueX0(double newX0) { rect.x0 = newX0; }
		void setValueX1(double newX1) { rect.x1 = newX1; }

	   private:
		bool state = false;

		struct Rect
		{
			double x0;
			double x1;
			double y0;
			double y1;
		} rect{};
	};

	class Marker
	{
	   public:
		Marker() : state(false), value(0.0) {}

		bool getState() const { return state; }
		void setState(bool newState) { state = newState; }

		double getValue() const { return value; }
		void setValue(double newValue) { value = newValue; }

	   private:
		bool state;
		double value;
	};

	bool cursorsEnabled = false;
	std::array<std::optional<double>, 2> cursorX{};
	std::array<std::optional<double>, 2> cursorY{};
	std::optional<double> cursorViewportStart;
	Marker trigger{};

	/* Plot settings exposed by the 1.4-style plot properties / table view. */
	bool connectPoints = true;               /* XY: join samples with lines */
	bool secondaryWriteEnabled = false;      /* Table: second write column */
	bool addressColumnEnabled = false;       /* Table: show address column */
	bool highlightEnabled = false;           /* Table: highlight read cell */
	HighlightCondition highlightCondition = HighlightCondition::ABOVE;
	double highlightThreshold = 0.0;
	uint32_t samplingRateLimit = 0;          /* 0 = Max, otherwise Hz */

	/* Live view / cursor options. */
	bool xAutoFollow = false; /* Curve: use the configured time span while following */
	bool followTime = true;   /* Curve: scroll without changing the current span */
	bool xAutoFit = false;     /* XY: continuous auto fit */
	bool xShowLabel = true;
	CursorMode cursorMode = CursorMode::X_ONLY;
	bool snapToSample = false;

	/* View automation for axis limits. */
	bool yAutoFit = false;      /* continuous auto fit */
	bool yAutoFitOnce = false;  /* fit once after start */
	bool yManualLimits = false;
	double yManualMin = -0.1;
	double yManualMax = 0.1;
	bool xyHasFitData = false;

	/* Trigger visualization. */
	bool hasTriggerTime = false;
	double triggerTime = 0.0;
	bool pendingTriggerView = false;
	double triggerViewStart = 0.0;
	double triggerViewEnd = 0.0;
	bool pendingYFitOnce = false;

	bool isValueHighlighted(double value) const;

	DragRect stats{};

	explicit Plot(const std::string& name);
	void setName(const std::string& newName);
	std::string getName() const;
	std::string& getNameVar();
	void setAlias(const std::string& newAlias);
	std::string getAlias() const;
	bool addSeries(Variable* var);
	bool acceptsSeries(const Variable& var) const;
	bool getArrayDisplay() const { return arrayDisplay; }
	void setArrayDisplay(bool enabled);
	void clearTriggerView();
	std::shared_ptr<Plot::Series> getSeries(const std::string& name);
	std::map<std::string, std::shared_ptr<Plot::Series>>& getSeriesMap();
	ScrollingBuffer<double>* getXAxisSeries();
	bool supportsCursors() const;
	bool removeSeries(const std::string& name);
	bool removeAllVariables();
	void renameSeries(const std::string& oldName, const std::string newName);
	std::vector<uint32_t> getVariableAddesses() const;
	std::vector<Variable::Type> getVariableTypes() const;
	bool addPoint(const std::string& varName, double value);
	void updateSeries();
	bool addTimePoint(double t);
	void erase();
	void setVisibility(bool state);
	bool getVisibility() const;
	bool& getVisibilityVar();

	void setType(Type newType);
	Type getType() const;

	/* TODO: Domain and TraceVarType should be in a derived class only */
	void setDomain(Domain newDomain);
	Domain getDomain() const;

	void setTraceVarType(TraceVarType newTraceVarType);
	TraceVarType getTraceVarType() const;

	void setIsHovered(bool isHovered);
	bool isHovered() const;

	Variable* getXAxisVariable();
	void setXAxisVariable(Variable* var);

	displayFormat getSeriesDisplayFormat(const std::string& name) const;
	void setSeriesDisplayFormat(const std::string& name, displayFormat format);
	std::string getSeriesValueString(const std::string& name, double value);
	static inline int floatPrecision = 6;

	int32_t statisticsSeries = 0;

   private:
	std::string name;
	std::string alias;
	std::map<std::string, std::shared_ptr<Series>> seriesMap;
	ScrollingBuffer<double> time;
	Series xAxisSeries;
	bool visibility = true;
	Type type = Type::CURVE;
	bool arrayDisplay = false;
	Domain domain = Domain::ANALOG;
	TraceVarType traceVarType = TraceVarType::F32;
	bool isHoveredOver = false;

	Marker mx0;
	Marker mx1;
};

#endif
